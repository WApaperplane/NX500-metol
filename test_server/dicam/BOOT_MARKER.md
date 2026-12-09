# 启动入口验证：离线探针

`boot_marker.sh` 是候选入口的被动时间标记，不安装或修改任何启动入口，也不启动相机功能。默认追加到 `/tmp/nxwa-boot-marker.log`，记录候选阶段、boot ID 和 uptime。文件位于临时目录，重启或恢复后可能丢失、保留或随快照恢复，不能仅凭日志存在或缺失判断入口是否执行。boot ID 和 uptime 在快照恢复场景中的含义也要结合实机证据判断。

阶段参数 `pre_app`、`post_app`、`resume` 仅用于标记调用点，并不证明其时序。应与同次采集的相机 App 进程身份、启动时间、unit 状态和恢复链证据比对；旧行不得当作本次执行证据。候选入口、日志采集方式及回退路径需要先确定，再进行实机试验。不要重启 di-camera-app。

探针返回码：0 为追加成功，1 为写入失败，2 为参数错误。若将来由启动链调用，应确保日志失败不会阻断原厂启动；单纯吞掉退出码也不能处理进程卡住，需要调用方另行设计超时。

离线验证（Linux/WSL）：

```sh
sh -n test_server/dicam/boot_marker.sh
python3 -m unittest -v test_server/dicam/test_boot_marker.py
```

测试使用独立临时目录模拟 proc 和日志，不访问相机，也不能验证相机的 systemd 或快照恢复时序。

## 2026-12-06 静态复检

对 2026-11-26 的 `E:/NXWA/rea-evidence/20261126-eye-log117/startup-before.tar` 使用 `audit_boot_archive.py` 按成员名读取，整包 SHA256 为 `d376a1567f4a39706534ffc669b95c63e1681e980cd16ada0e20681bec67f26d`，与 `docs/current/EYE_LOG117_MIGRATION_2026-11-26.md` 的记录一致。备份中 `hib_post.service` SHA256 为 `9fc3e5aa13b282b63a68c45bb7277497b61195aac0a8c585dd9d189553cfe4f8`，与 WSL 原厂 1.12 rootfs 文件一致，命令是 `swapoff -a`；备份中 App unit 含 T2 的 `ExecStartPre`。这只证明备份时磁盘文件的内容，不证明当时 systemd 内存加载了这些定义或执行了它们，也不代表今天机身的状态。

`docs/current/REBUILD_PATH_DECISION_2026-11-27.md` §1.1 将 `camera-startup-details.txt` 中紧接 `hib_post.path` 的 shell 片段判为 `hib_post.service`，但该采集文件未标明片段来源；具名 tar 成员与该判断相矛盾。应撤销“该备份里的 hib_post.service 被替换为 init.sh 钩子”的说法，不能仅凭相邻输出确定 shell 脚本的路径。历史记录原文保留供追溯。

原厂 `hib_post.path` 监视 `/tmp/.hib_post`，原厂服务的 `After=di-camera-app.service` 是启动排序约束，不能单凭它证明 App 取景已就绪或新的依赖会在快照恢复时运行。已有 10 月 P5 实机失败证据仍适用：unit 文件在磁盘上存在不等于恢复后的 PID 1 采用了新配置。恢复后自启动与 App 前 preload 入口均未解决；先收集具名文件、加载态及跨启动的执行证据，再选择接线方案。

复核命令：

```sh
python3 test_server/dicam/audit_boot_archive.py /mnt/e/NXWA/rea-evidence/20261126-eye-log117/startup-before.tar
python3 -m unittest -v test_server/dicam/test_boot_marker.py test_server/dicam/test_audit_boot_archive.py
```

WSL 中以 `LC_ALL=C` 运行 `qemu-arm-static -L /opt/nxks2/rootfs-112 /opt/nxks2/rootfs-112/bin/bash`，对探针做 `-n` 检查并执行一次 `post_app`，成功输出一条标记。这里仅 shell 是 ARM 原厂程序，外部命令和 `/proc` 来自主机；这不模拟相机的系统服务或启动流程。不设 `LC_ALL=C` 时该原厂 bash 在宿主 locale 下断言失败，不能据此推断机身行为。

## 只读启动状态采集器

`probe_boot_state.sh` 输出 boot ID、uptime、bootmode、`.hib_post`、App 与 keyscan 进程身份、磁盘 unit 及 PID 1 的 unit 属性。`systemctl show` 使用每次 5 秒的 `timeout`；缺少 `timeout` 时标记不可用并跳过，超时或查询失败显示返回码。它不写相机文件、不控制服务；输出应由调用者保存。程序退出为 0 不代表每个数据项都成功，须检查缺失字段和 `collector_rc`。

进程扫描来自 `/proc/*/exe`，`unreadable_exe_count` 包括无权限、进程退出等情况；非零时计数只是下限。三次 unit 查询不是原子快照，必须结合 boot ID、进程 stat 和采集时间复核。空的 `.hib_post` 文件不证明本次启动创建，PID 1 的 `After`、`Wants` 与 ExecStart 也不单独证明程序已执行。当前 `init.sh` 无条件后台启动 keyscan；若未来引入另一入口，应先解决并发和重复进程，不能简单并列两条钩子。

## 单实例候选

`scripts/keyscan-start.sh` 是尚未接线的实验入口：用 BusyBox `flock` 串行化检查与启动，已有同名进程时跳过，启动后检查 pidof 是否包含新进程的 PID。监督进程在子进程退出前持有锁，锁描述符不传给 keyscan；即使启动观察超时，监督进程仍持锁。离线测试覆盖重复、并发、缺文件、启动失败及延迟启动；ARM BusyBox 的 flock 描述符锁在 QEMU 用户态与宿主 flock 互斥测试通过。

边界：旧 `init.sh` 不使用此锁，因此当前无法防止它与本入口并发；其他不使用同一锁的启动者也一样。监督进程异常退出时锁会释放，不能保证子进程同时退出。pidof 的同名结果不能证明是本项目的进程；三秒内不可见也不能证明子进程不会稍后出现，超时后的监督进程仍持锁，不能把超时理解为已回滚。进程可见不等于按键设备可用。这些边界、相机版 pidof 行为、恢复场景及错误处理均须解决或验证后，才能替换现有启动行。

QEMU 用户态第一次集成检查中，ARM BusyBox `pidof` 未识别宿主 fixture。`-strace` 显示原因是 `-L` 指向的解包 rootfs 自带空 `/proc`，QEMU 读取了这个空目录。测试改用仅链接原厂 `lib`、`usr`、`etc` 的临时加载前缀，让 `/proc` 回退至宿主后，真实 ARM BusyBox 的 `flock`、`mktemp`、`pidof` 与启动候选的组合测试通过。fixture 的 keyscan 是宿主编译的进程，并非相机程序；仍不能以此证明真实机身行为。

进程退出后监督进程释放锁、后续重新启动的路径也在上述 ARM BusyBox 集成测试中通过。

## FilmLab 无卡依赖复核

仅替换 `filmlab.sh` 的 `/mnt/mmc/filmlab` 目录不足以完成无卡支持：NXUI 原生代码默认读取 `/mnt/mmc/filmlab/recipes.txt`，但启动器可通过 `--recipes` 指定路径；配方备份、生成结果和配置也与 `$LAB` 绑在一起。设备上的种子位于 `/opt/usr/nx-ks/filmlab/recipes.json`，随包覆盖更新，不能直接作为用户可写配方库。

已增加显式选库接口：`FILMLAB_LAB` 同时作用于引擎和 NXUI 启动器；`FILMLAB_STORAGE=auto` 时按挂载表选择 SD 或内部库；均不设置时保持原 SD 路径。选到内部库时 `filmlab-internal-init.sh` 在首次调用时将种子复制到 `/opt/usr/nxwa-data/filmlab/recipes.json`，通过独占链接发布，已有内部用户库不覆盖。有 SD 挂载时即使卡上配方缺失也不会悄悄切到内部库；挂载信息不可读或没有根挂载时拒绝自动选择。NXUI 将所选库通过环境变量固定给本次进程和子进程，因此插拔卡后重新打开面板才重新选择。两个库不会自动合并或同步。自动模式尚未作为默认设置、部署到机身或验证真实拔插，完整无卡功能仍未完成。

种子复制前后及临时文件各做 SHA-256 校验，复制短写或种子发生变化时不发布；并发初始化由独占链接解决。宿主测试覆盖短写、并发、原有用户库与缺种子；ARM BusyBox 的 `mktemp`、`sha256sum` 参与 QEMU 用户态初始化测试。

## LUT 无卡边界

`scripts/lut.sh` 的库、状态、登记表备份仍固定在 SD 卡。只改脚本目录会使保存与恢复访问不同文件，不能作为无卡 LUT 方案。

ARM 工具源码已添加可选 `--internal`（仅 Still/BV 命令，须显式给槽位参数），默认仍使用 SD 路径。`backup-paths [--internal]` 只输出路径、不访问设备。测试在临时 chroot 中使用普通稀疏文件代替 `/dev/mem`，以真实 ARM 编译产物经 QEMU 验证 Still6 和 BV12 的 SD/内部备份、写入与恢复，验证缺失备份和备份目录时不会写入模拟表。14 项既有登记表静态和参考镜像保护测试亦通过。

已重建发行用 `scripts/lut/nx_regtabwrite.arm` 并接入 `lut.sh`：显式设置 `LUT_BACKUP=internal` 才选择机内备份，默认仍为 SD。脚本先检查工具路径协议，并在 tmpfs 按启动周期固定所选位置；旧的未标记还原点按 SD 处理，跨位置恢复被拒绝。还原后 A18 会话备份仍存在，因此本次启动内保持原选择。脚本模拟测试覆盖首次切表、还原、旧工具拒绝与模式不一致。

显式设置 `LUT_STORAGE=internal` 可选择机内表库和顺序状态，并要求机内备份；NXUI 读取同一个位置，切换库时清除旧列表缓存。`lut-internal-import.sh` 是显式执行的增量导入，复制 SD 的标准及 `_vlog` 表到机内，不覆盖现有文件；`.bin` 验证 19712 字节，源和副本做 SHA-256 校验。失败可能只导入一部分，重试会保留已导入内容；不会自动同步或删除用户文件。常规默认仍使用 SD。自动启动和首次安装尚未接入，QEMU 文件映射不能替代机身硬件、DMA 或电源中断验证。

## 持久配置与数据位置

程序之外的机内用户数据统一放在 `/opt/usr/nxwa-data/`，与现有卸载脚本删除的 `/opt/usr/nx-ks/` 分开。路径协议同步写入 LUT ARM 工具；不迁移任何已存在的旧目录。`storage-configctl.sh set <sd|internal> <sd|auto|internal>` 显式保存 LUT 和 FilmLab 选择，未配置时仍默认 SD。配置解析不执行 shell 文本，异常、重复项和缺项会拒绝；环境变量可作临时覆盖。写配置时持有 LUT 锁，并拒绝与当前启动周期内登记表备份位置冲突的切换。更改 LUT 位置可能需要正常重启后再进行。配置和导入只是离线实现，尚未安装到相机或做真实升级/卸载验证。

`internal-setup.sh check` 只读核对 NX500 1.12、SD 挂载、标准 LUT 候选、配方种子和运行文件以及 LUT 工具的内部路径协议；`prepare` 在此基础上初始化内部配方、增量导入 LUT、sync 后才设置内部配置。失败时可能保留已安全导入的文件，但在配置更新步骤之前不会修改配置；配置写入最后一次 sync 失败时结果可能已生效，须读取配置确认。候选 `.bin` 仅检查大小，不能凭此证明色彩内容正确。以上路径是供审查的开发入口，尚未经机身验收，未自动运行。
