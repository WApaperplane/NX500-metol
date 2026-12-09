"""NXUI 的 rvf: 伪命令 —— 源码契约（不启动相机、不需要 X）。

三条交互在代码里的落点必须同时成立，缺一条就会把面板留在一个"按键没人收"
的状态：

  1. 先起会话、再 restore_focus/unmap —— 起会话要读原厂 GUI 状态，面板
     还盖着时预检可能过不了；顺序反过来则启动失败时面板已经消失。
  2. start 必须带原厂窗口 ID（prev_focus），且 None 时拒绝 —— rvf 用它认
     调用方，随便给一个数字会在回场时对不上。
  3. 会话启动命令结束即退出面板，不驻留轮询 —— 图传的退出归原厂，
     NXUI 只负责把面板收干净。

这里只断言源码结构与菜单/翻译的一致性；真正的时序仍要上机看。
"""
from pathlib import Path
import json
import unittest

REPO = Path(__file__).resolve().parents[2]
SRC = REPO / "test_server/nxui/nxui.c"
ZH_MENU = REPO / "scripts/gui_network.NX500"
EN_MENU = REPO / "i18n/en/scripts/gui_network.NX500"
EN_JSON = REPO / "test_server/nxui/i18n/en.json"


class RvfUiContractTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.text = SRC.read_text(encoding="utf-8")
        start = cls.text.index('if (!strncmp(it->command, "rvf:", 4))')
        end = cls.text.index("if (it->command[0] == '@')", start)
        cls.branch = cls.text[start:end]

    def test_menu_entries_exist_in_both_languages(self):
        for path in (ZH_MENU, EN_MENU):
            lines = path.read_text(encoding="utf-8").splitlines()
            buttons = [l for l in lines if l.startswith("button|")]
            actions = [l.rsplit("|", 1)[-1] for l in buttons]
            self.assertIn("rvf:toggle", actions, path)
            self.assertEqual(actions.count("rvf:toggle"), 1, path)
            # 开/停不再各占一个按钮：同一个入口先查状态再决定。
            self.assertNotIn("rvf:start", actions, path)
            self.assertNotIn("rvf:stop", actions, path)

    def test_three_verbs_are_dispatched(self):
        for verb in ("start", "stop", "toggle", "status"):
            self.assertIn('!strcmp(verb, "%s")' % verb, self.branch)

    def test_start_requires_the_native_window(self):
        self.assertIn("prev_focus == None", self.branch)
        self.assertIn("nxwifi-rvf.sh start %lu", self.branch)
        self.assertIn("(unsigned long)prev_focus", self.branch)

    def test_start_unmaps_only_after_the_child_is_spawned(self):
        spawn = self.branch.index("start_child(9")
        restore = self.branch.index("restore_focus()", spawn)
        unmap = self.branch.index("XUnmapWindow", spawn)
        self.assertLess(spawn, restore)
        self.assertLess(restore, unmap)

    def test_start_leaves_the_panel_not_polling(self):
        # kind 9 的收尾必须是"退出面板"，不是继续轮询；轮询会把 child 槽占住。
        tail = self.text[self.text.index("} else if (busy_kind == 9) {"):]
        tail = tail[:tail.index("} else if (busy_kind == 10) {")]
        self.assertIn("quit = 1", tail)
        self.assertNotIn("start_child", tail)

    def test_status_is_flattened_into_the_status_line(self):
        block = self.text[self.text.index("} else if (busy_kind == 10) {"):]
        block = block[:block.index("} else if (busy_kind == 5) {")]
        self.assertIn("busy_kind == 10", block)
        self.assertIn("图传 %s", block)

    def test_toggle_decides_from_status_before_starting(self):
        """一个入口：先跑 status，再按 running 决定停还是起。"""
        block = self.text[self.text.index("} else if (busy_kind == 11) {"):]
        block = block[:block.index("} else if (busy_kind == 5) {")]
        self.assertIn('strstr(output, "running=1")', block)
        self.assertIn("start_child(2", block)   # 在跑 → stop
        self.assertIn("start_child(9", block)   # 没跑 → start
        self.assertIn("XUnmapWindow", block)    # 起会话成功后才让位

    def test_failure_banner_keeps_a_tab_separated_ttl(self):
        # banner 文件格式是 "<文本>\t<秒>"；把 ttl 拼进待翻译字面量会让
        # make_en 多转义一层，英文版变成字面反斜杠。
        self.assertIn('fprintf(bf, "%s\\t5\\n", "图传启动失败 · 见 /tmp/nxui-rvf.log")',
                      self.text)

    def test_every_new_string_has_an_english_entry(self):
        table = json.loads(EN_JSON.read_text(encoding="utf-8"))
        for key in ("图传 %s", "图传状态读取失败", "找不到原厂窗口 · 无法启动图传",
                    "图传启动失败 · 无法创建进程", "正在停止图传…", "图传停止失败",
                    "正在读取图传状态…", "未知图传命令",
                    "图传启动失败 · 见 /tmp/nxui-rvf.log"):
            self.assertIn(key, table)


if __name__ == "__main__":
    unittest.main()
