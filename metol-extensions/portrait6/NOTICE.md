# NOTICE — Portrait6 / af-normal 源码归属

本目录源码**不是** Metol 原创，逐字来自上游项目，按 AGPL-3.0-only 同证合并。

| 文件/目录 | 来源 |
|---|---|
| `eye-af/` `portrait/` `weights/` `build.py` | `NoireSchwarz/NX500_SRW_reprocessing_6.5K-oversampling`，`release/0.4.1/source/portrait6/`，commit `4c3b824` |
| `af-normal/` | 同上，`release/0.4.1/source/af-normal/` |
| `common/` `core/` | 同上，`release/0.4.1/source/{common,core}/` |

第三方：

- **YuNet** 权重与量化参数：MIT，见上游 `release/0.4.1/licenses/YuNet-MIT.txt`；模型来自 OpenCV Zoo `face_detection_yunet_2026may.onnx`，固定提交 `47534e27c9851bb1128ccc0102f1145e27f23f98`。
- 原厂 `libc.so.6` / `libdl.so.2` / `librt.so.1` / `libm.so.6` 仅用于链接，**不入库、不随包分发**。

改动记录：本仓库只做路径归档与构建参数适配，未修改算法代码。若后续改动，必须在此文件记录并重新验收。
