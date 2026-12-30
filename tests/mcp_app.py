"""Check the MCP tools against a real Aegisub, which runs with a profile of its own.

Usage: mcp_app.py path/to/aegisub path/to/aegisub-mcp [test...]

On Linux it runs in Xvfb, so that no window appears.
"""

import json
import os
import pathlib
import signal
import subprocess
import sys
import tempfile
import time

SOURCE = pathlib.Path(__file__).resolve().parent.parent

SCRIPT = """\
[Script Info]
Title: Test
ScriptType: v4.00+
PlayResX: 640
PlayResY: 360

[V4+ Styles]
Format: Name, Fontname, Fontsize, PrimaryColour, SecondaryColour, OutlineColour, BackColour, Bold, Italic, Underline, StrikeOut, ScaleX, ScaleY, Spacing, Angle, BorderStyle, Outline, Shadow, Alignment, MarginL, MarginR, MarginV, Encoding
Style: Default,Arial,20,&H00FFFFFF,&H000000FF,&H00000000,&H80000000,0,0,0,0,100,100,0,0,1,2,2,2,10,10,10,1
Style: Sign,Arial,30,&H0000FFFF,&H000000FF,&H00000000,&H00000000,-1,0,0,0,100,100,0,0,1,0,0,5,0,0,0,1

[Events]
Format: Layer, Start, End, Style, Name, MarginL, MarginR, MarginV, Effect, Text
Dialogue: 0,0:00:01.00,0:00:02.00,Default,Alice,0,0,0,,Bonjour, ça va ?
Dialogue: 1,0:00:02.00,0:00:04.00,Sign,,0,0,5,,{\\pos(320,180)}PANNEAU
Comment: 0,0:00:03.00,0:00:05.00,Default,,0,0,0,,à vérifier
Dialogue: 0,0:00:05.00,0:00:06.00,Missing,Bob,0,0,0,,Fin
"""


class ToolFailure(Exception):
    pass


class Client:
    """An MCP client, connected through aegisub-mcp"""

    def __init__(self, bridge, env):
        self.process = subprocess.Popen([bridge], env=env, stdin=subprocess.PIPE, stdout=subprocess.PIPE)
        self.last_id = 0
        self.request("initialize", {
            "protocolVersion": "2025-06-18",
            "capabilities": {},
            "clientInfo": {"name": "test", "version": "1"},
        })
        self.send({"jsonrpc": "2.0", "method": "notifications/initialized"})

    def send(self, message):
        self.process.stdin.write(json.dumps(message).encode() + b"\n")
        self.process.stdin.flush()

    def start(self, method, params):
        self.last_id += 1
        self.send({"jsonrpc": "2.0", "id": self.last_id, "method": method, "params": params})
        return self.last_id

    def wait(self, id):
        while True:
            line = self.process.stdout.readline()
            if not line:
                raise RuntimeError("aegisub-mcp exited")
            message = json.loads(line)
            if message.get("id") == id:
                return message

    def request(self, method, params):
        message = self.wait(self.start(method, params))
        if "error" in message:
            raise ToolFailure(message["error"]["message"])
        return message["result"]

    def raw(self, tool, **arguments):
        """Call a tool, and get its content blocks"""
        result = self.request("tools/call", {"name": tool, "arguments": arguments})
        if result.get("isError"):
            raise ToolFailure(" ".join(block.get("text", "") for block in result["content"]))
        return result["content"]

    def text(self, tool, **arguments):
        return self.raw(tool, **arguments)[0]["text"]

    def __call__(self, tool, **arguments):
        return json.loads(self.text(tool, **arguments))

    def close(self):
        self.process.stdin.close()
        self.process.wait(10)


class Aegisub:
    def __init__(self, executable, directory, env, files):
        self.log = open(directory / "output.txt", "ab")
        self.process = subprocess.Popen([executable, *files], env=env, cwd=directory, stdout=self.log, stderr=self.log)

    def close(self):
        if self.process.poll() is None:
            self.process.terminate()
        self.process.wait(10)
        self.log.close()


class Environment:
    def __init__(self, aegisub, bridge, directory):
        self.executable = str(pathlib.Path(aegisub).resolve())
        self.bridge = str(pathlib.Path(bridge).resolve())
        self.directory = pathlib.Path(directory)
        self.running = []
        self.xvfb = None

        user = self.directory / "user"
        user.mkdir()
        (user / "config.json").write_text(json.dumps({
            "App": {"First Start": False, "Language": "en_US", "Auto": {"Check For Updates": False, "Load Linked Files": 0}},
            "MCP": {"Enabled": True},
        }))
        self.env = os.environ | {
            "AEGISUB_DATA_DIR": str(SOURCE),
            "AEGISUB_USER_DIR": str(user),
            "AEGISUB_MCP_DIR": str(self.directory / "mcp"),
        }
        if sys.platform == "linux":
            read, write = os.pipe()
            self.xvfb = subprocess.Popen(
                ["Xvfb", "-displayfd", str(write), "-screen", "0", "1280x1024x24", "-nolisten", "tcp"],
                pass_fds=[write], stderr=subprocess.DEVNULL)
            os.close(write)
            with os.fdopen(read) as pipe:
                self.env["DISPLAY"] = ":" + pipe.readline().strip()
            self.env["GDK_BACKEND"] = "x11"
            self.env.pop("WAYLAND_DISPLAY", None)

    def write(self, name, content):
        path = self.directory / name
        path.write_text(content, encoding="utf-8")
        return path

    def start(self, *files):
        """Start Aegisub and connect to it"""
        aegisub = Aegisub(self.executable, self.directory, self.env, [str(file) for file in files])
        self.running.append(aegisub)
        client = self.connect()
        for _ in range(300):
            try:
                if any(window["title"] == str(files[0]) if files else True for window in client("list_windows")):
                    return aegisub, client
            except json.JSONDecodeError:
                pass
            if aegisub.process.poll() is not None:
                raise RuntimeError("Aegisub exited: " + (self.directory / "output.txt").read_text())
            time.sleep(0.05)
        raise RuntimeError("Aegisub doesn't accept connections")

    def connect(self):
        client = Client(self.bridge, self.env)
        self.running.append(client)
        return client

    def stop(self):
        for process in reversed(self.running):
            process.close()
        self.running.clear()

    def close(self):
        self.stop()
        if self.xvfb:
            self.xvfb.terminate()
            self.xvfb.wait()


def fails(function, *arguments, **named):
    """Call a function which must fail, and get the error"""
    try:
        result = function(*arguments, **named)
    except ToolFailure as error:
        return str(error)
    raise AssertionError(f"Expected a failure, not {result}")


def test_read(env):
    path = env.write("read.ass", SCRIPT)
    _, call = env.start(path)

    status = call("get_status")
    script = status["script"]
    assert script["path"] == str(path), script
    assert script["lines"] == 4 and script["styles"] == 2 and not script["unsaved_changes"], script
    assert script["resolution"] == {"width": 640, "height": 360}, script
    assert status["video"] is None and status["audio"] is None and "open_dialog" not in status, status

    result = call("list_lines")
    lines = result["lines"]
    assert result["matches"] == 4 and "next_offset" not in result, result
    assert lines[0]["text"] == "Bonjour, ça va ?" and lines[0]["actor"] == "Alice", lines
    assert lines[1] == {
        "id": lines[1]["id"], "number": 2, "start_ms": 2000, "end_ms": 4000, "style": "Sign", "layer": 1,
        "margin_vertical": 5, "text": "{\\pos(320,180)}PANNEAU",
    }, lines

    def numbers(**arguments):
        return [line["number"] for line in call("list_lines", **arguments)["lines"]]

    assert numbers(type="comment") == [3]
    assert numbers(type="dialogue", limit=2) == [1, 2]
    assert call("list_lines", limit=2, offset=1)["next_offset"] == 3
    assert numbers(text="ÇA VA") == [1]
    assert numbers(from_ms=2000, to_ms=5000) == [2, 3]
    assert numbers(style="Sign") == [2] and numbers(actor="Bob") == [4]
    assert "There is no line with ID 123456" in fails(call, "list_lines", ids=[123456])
    assert "open video" in fails(call, "list_lines", frames=True)

    call.text("set_selection", ids=[lines[1]["id"], lines[3]["id"]], active=lines[3]["id"])
    assert numbers(selected=True) == [2, 4]
    assert call("get_status")["script"]["active_line"] == lines[3]["id"]

    styles = call("list_styles")
    assert [(style["name"], style["lines"]) for style in styles["styles"]] == [("Default", 2), ("Sign", 1)], styles
    assert styles["used_but_missing"] == ["Missing"] and styles["styles"][1]["primary_color"] == "&H0000FFFF", styles
    assert call("get_script_info")["info"]["Title"] == "Test"


def test_all_tools_exist(env):
    _, call = env.start()
    for tool in call.request("tools/list", {})["tools"]:
        if not tool["inputSchema"].get("required"):
            continue
        assert "Missing argument" in fails(call, tool["name"]), tool
    log = "".join(file.read_text() for file in (env.directory / "user" / "log").glob("*.json"))
    assert "isn't implemented" not in log, log


def test_open_dialog(env):
    # Shows an error about the broken file, and waits for the user to close it
    aegisub = Aegisub(env.executable, env.directory, env.env, [str(env.write("broken.mkv", "not a video"))])
    env.running.append(aegisub)
    call = env.connect()
    for _ in range(200):
        try:
            if "open_dialog" in call("get_status"):
                break
        except ToolFailure:
            pass
        time.sleep(0.05)
    else:
        raise AssertionError("No dialog came up")
    lines = call("list_lines")["lines"]
    assert "Aegisub is busy" in fails(call, "set_selection", ids=[lines[0]["id"]])


def test_launch(env):
    call = env.connect()
    message = call.text("launch_aegisub")
    try:
        assert "Aegisub was started" in message, message
        assert call("get_status")["script"]["lines"] == 1
    finally:
        os.kill(int(call("list_windows")[0]["id"]), signal.SIGTERM)


def test_two_processes(env):
    first, _ = env.start(env.write("first.ass", SCRIPT))
    second, call = env.start(env.write("second.ass", SCRIPT))
    assert "Several Aegisub windows" in fails(call, "get_status")
    windows = {pathlib.Path(window["title"]).name: window["id"] for window in call("list_windows")}
    call.text("select_window", id=windows["second.ass"])
    assert call("get_status")["script"]["path"].endswith("second.ass")

    second.close()
    lines = call("list_lines")["lines"]
    assert "No running" not in str(lines)


def test_disabled(env):
    config = env.directory / "user" / "config.json"
    enabled = config.read_text()
    config.write_text(json.dumps(json.loads(enabled) | {"MCP": {"Enabled": False}}))
    try:
        aegisub = Aegisub(env.executable, env.directory, env.env, [])
        env.running.append(aegisub)
        call = env.connect()
        time.sleep(3)
        assert "enable the MCP server" in fails(call, "get_status")
    finally:
        env.stop()
        config.write_text(enabled)


def main():
    tests = {name[5:]: function for name, function in globals().items() if name.startswith("test_")}
    selected = sys.argv[3:] or list(tests)
    failed = False
    with tempfile.TemporaryDirectory() as directory:
        env = Environment(sys.argv[1], sys.argv[2], directory)
        try:
            for name in selected:
                start = time.time()
                try:
                    tests[name](env)
                    print(f"ok      {name} ({time.time() - start:.1f} s)", flush=True)
                except Exception as error:
                    failed = True
                    line = error.__traceback__
                    while line.tb_next and line.tb_next.tb_frame.f_code.co_filename == __file__:
                        line = line.tb_next
                    print(f"FAILED  {name}, line {line.tb_lineno}: {type(error).__name__}: {str(error)[:2000]}", flush=True)
                finally:
                    env.stop()
        finally:
            env.close()
    return failed


if __name__ == "__main__":
    sys.exit(main())
