"""Toggle binds: the keybind indicator and the movement features must share one state.
Run: python checks/bind_toggle_test.py (finds vcvars64 itself)."""

import pathlib
import re
import subprocess
import sys
import tempfile

ROOT = pathlib.Path(__file__).resolve().parents[1]
VCVARS = r"C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat"

STUBS = r"""
#include <cstdio>
#include <mutex>
#include <unordered_map>
#include <utility>
struct key_bind_t { int m_key, m_key_style; };
struct { bool m_opened = false, m_typing = false; } g_menu;
static bool g_down = false;
typedef unsigned long DWORD;
static int GetForegroundWindow() { return 0; }
static void GetWindowThreadProcessId(int, DWORD* p) { *p = 1; }
static DWORD GetCurrentProcessId() { return 1; }
static int GetAsyncKeyState(int) { return g_down ? 0x8000 : 0; }
namespace n_practice {
	bool keys_blocked() { return g_menu.m_opened; }
	bool binds_blocked() { return g_menu.m_typing; }
	bool key_down(int) { return g_down; }
	bool bind_active(const key_bind_t& bind);
}
"""

MAIN = r"""
bool n_practice::bind_active(const key_bind_t& bind) { return bind_live(bind); }
static key_bind_t ps{ 5, 2 };
static bool enabled = true, shown = false, active = false;
static void frame() { active = n_practice::bind_active(ps); if (enabled) shown = INDICATOR(ps); }
static void tap() { g_down = true; frame(); g_down = false; frame(); }
static int fails = 0;
static void same(const char* what, bool want) {
	if (shown != active || active != want) { printf("FAIL %s: indicator %d, feature %d, want %d\n", what, shown, active, want); fails++; }
}
int main() {
	tap(); same("tap on", true);
	tap(); same("tap off", false);
	enabled = false; tap(); enabled = true; frame(); same("tap while disabled", true);
	tap(); same("tap after", false);
	g_menu.m_opened = true;
	tap(); same("tap under menu", true);
	g_menu.m_typing = true; tap(); same("tap while typing", true);
	const key_bind_t always{ 0, 0 }, hold{ 6, 1 };
	g_down = true;
	if (bind_live(hold)) { puts("FAIL hold while typing"); fails++; }
	g_menu.m_typing = false;
	if (!bind_live(hold) || !bind_live(always)) { puts("FAIL hold / always under menu"); fails++; }
	g_down = false;
	g_menu.m_opened = false; frame(); same("menu closed again", true);
	puts(fails ? "FAILED" : "ok");
	return fails;
}
"""


def function(source, head):
    return re.search(r"^(\t?)" + re.escape(head) + r".*?^\1}\n", source, re.S | re.M)[0]


def main():
    practice = (ROOT / "core/features/practice/practice.cpp").read_text(encoding="utf-8")
    draw = pathlib.Path(sys.argv[1]) if len(sys.argv) > 1 else ROOT / "core/features/indicators/indicators_draw.cpp"
    draw = draw.read_text(encoding="utf-8")
    call = re.search(r"const auto key  = .*?return ([\w:]+)\( GET_VARIABLE\( bind, key_bind_t \) \)", draw)[1]
    own = function(draw, "bool " + call + "(") if "::" not in call else ""
    code = STUBS + function(practice, "static bool bind_live(") + own + MAIN.replace("INDICATOR", call)
    with tempfile.TemporaryDirectory() as work:
        work = pathlib.Path(work)
        (work / "t.cpp").write_text(code, encoding="utf-8")
        (work / "b.bat").write_text(f'@call "{VCVARS}" >nul 2>nul\n@cl /nologo /EHsc /std:c++latest t.cpp\n')
        subprocess.run(["cmd", "/c", str(work / "b.bat")], cwd=work, check=True)
        return subprocess.run([str(work / "t.exe")], cwd=work).returncode


if __name__ == "__main__":
    sys.exit(main())
