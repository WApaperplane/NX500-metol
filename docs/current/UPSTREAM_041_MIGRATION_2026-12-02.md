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
- 未修改任何现有运行路径，未产出新二进制，**包内容与 1.15.10 一致**。

## 三、阻塞项

| 阻塞 | 影响 | 解法 |
|---|---|---|
| Zig 0.13.0 不在本机（原 `D:` 已删除） | 无法交叉编译 | 下载 zig-windows-x86_64-0.13.0 到 `E:/tools/zig/` |
| NX500 1.12 stock libs 缺（`libc.so.6` 等 4 个） | 链接失败 | 相机开机后 `scp /lib/lib{c,dl,rt,m}.so*`；或从 rootfs 镜像提取 |
| 相机离线（`.104/.106/.107` 22 端口全闭） | 无法取库、无法真机验证 | 开一次 Wi-Fi |
| 上游哈希门 | 守卫链按 sha256 认库 | 新库必须重算并写入 `verify-payload.sh` 清单 |

## 四、分期与验收

### M1 眼控 AF（YuNet）

1. 构建 `nxl-eye-af.so`（参数见 `metol-extensions/portrait6/README.md`）。
2. ARM 回放：跑上游 `tests/` 与我们的 `contrib/nx500-eye-af/tests`，要求眼框稳定序列 0 次全脸误发布。
3. 打包进 EYE28 载荷（替换眼库，不改 `prepare.sh` 逻辑），重算 `payload.sha256`。
4. 真机：`RESULT=PREPARED_NOT_ARMED` → 冷启动 → 人眼框覆盖单眼三张连拍。

**验收**：三张 JPEG 的原厂 AF 区域都落在同一只眼上；CPU p95 不高于现有 EYE28。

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
