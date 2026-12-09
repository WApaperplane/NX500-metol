# RVF 0.4.1 迁移载荷（离线阶段）

来源：NoireSchwarz 的 `NX500_SRW_reprocessing_6.5K-oversampling`，0.4.1 集成发布及其公开源码。许可证见本目录 `LICENSE`、`NOTICE.md`；源码保留原有版权和 SPDX 标注。

这里保存上游网络源码、网页、服务程序、射频组件、校验器和原版 `wifi.sh`。`process.sh` 从上游源码工作树取得，其哈希与 0.4.1 `wifi.manifest` 一致。`source.sha256` 记录所带 82 个源文件。运行仓库根目录的 `python tools/extensions/verify_rvf041.py` 可检查 11 个载荷和全部清单内源码，检查不执行相机程序。

**已接入 NXUI 的图传入口（`rvf:start|stop|status`），未上机；不接入现有热点控制链，也不自动安装。** 原版服务使用 `/opt/usr/nx-lut-lite` 固定路径及自身进程身份、热点租约和原厂图传状态；Metol 现有旧版网络组件也占用该路径，不能直接覆盖或并行启动。`wifi.sh rvf` 还需要原厂窗口 ID；NXUI 用 `prev_focus` 提供，并在起会话前收起面板、交回焦点（见 `docs/current/RVF041_INTEGRATION_2026-12-06.md` §5）。状态响应可能含 Wi-Fi 密码，接入层不得写入普通日志。

已有验证：载荷哈希和缺失/篡改拒绝；上游状态解析器的正常与错误消息；ARM 服务器在无相机的隔离 chroot 下拒绝运行；Wi-Fi 服务源码的宿主语法检查。未做相机启动、热点、网页遥控、拍照后续流、半按退出或恢复的实机验证。不得以这些离线检查宣称图传已可用。
