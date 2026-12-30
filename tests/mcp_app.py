"""Check the MCP tools against a real Aegisub, which runs with a profile of its own.

Usage: mcp_app.py path/to/aegisub path/to/aegisub-mcp [test...]

On Linux it runs in Xvfb, so that no window appears.
"""

import array
import base64
import json
import math
import os
import pathlib
import signal
import subprocess
import sys
import tempfile
import time
import wave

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
            # The dialogs these would open when a video is opened
            "Video": {"No LayoutRes in Script": 0, "No YCbCr Matrix in Script": 0, "Untagged Matrix Warning": False},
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


def write_video(path, width=320, height=180, frames=60):
    """Make a video of a red square of 20 pixels which moves over a blue
    background. On frame n, its center is at (40 + 3n, 50 + n)."""
    # Limited range BT.601
    blue, red = (41, 240, 110), (81, 90, 240)
    with open(path, "wb") as file:
        file.write(f"YUV4MPEG2 W{width} H{height} F25:1 Ip A1:1 C444\n".encode())
        for frame in range(frames):
            left, top = 30 + 3 * frame, 40 + frame
            file.write(b"FRAME\n")
            for back, square in zip(blue, red):
                empty = bytes([back]) * width
                filled = empty[:left] + bytes([square]) * 20 + empty[left + 20:]
                file.write(empty * top + filled * 20 + empty * (height - top - 20))
    return path


def write_audio(path, seconds=6, rate=16000):
    """Make a WAV file with a tone from 2 to 3 seconds"""
    with wave.open(str(path), "wb") as file:
        file.setnchannels(1)
        file.setsampwidth(2)
        file.setframerate(rate)
        tone = array.array("h", (int(16000 * math.sin(i * 2 * math.pi * 500 / rate)) for i in range(rate)))
        if sys.byteorder == "big":
            tone.byteswap()
        file.writeframes(bytes(4 * rate) + tone.tobytes() + bytes(2 * rate * (seconds - 3)))
    return path


def jpeg_size(data):
    """Get the width and height of a JPEG image"""
    assert data[:2] == b"\xff\xd8", data[:10]
    position = 2
    while data[position + 1] not in (0xC0, 0xC1, 0xC2):
        position += 2 + int.from_bytes(data[position + 2:position + 4], "big")
    return int.from_bytes(data[position + 7:position + 9], "big"), int.from_bytes(data[position + 5:position + 7], "big")


def view(call, tool, **arguments):
    """Get the description of an image, and check that it has the right size"""
    text, image = call.raw(tool, **arguments)
    data = base64.b64decode(image["data"], validate=True)
    if directory := os.environ.get("MCP_TEST_IMAGES"):
        (pathlib.Path(directory) / f"{tool}-{call.last_id}.jpg").write_bytes(data)
    return json.loads(text["text"]), jpeg_size(data)


def wait_until(function):
    """Wait for a function to return something, and get it"""
    for _ in range(200):
        if result := function():
            return result
        time.sleep(0.05)
    raise AssertionError("Nothing happened")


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


def test_view(env):
    script = env.write("view.ass", SCRIPT)
    _, call = env.start(script, write_video(env.directory / "video.y4m"))

    video = wait_until(lambda: call("get_status")["video"])
    assert video["resolution"] == {"width": 320, "height": 180} and video["frames"] == 60 and video["fps"] == 25, video

    # The script's resolution is twice that of the video
    info, size = view(call, "view_frame", frame=50, grid=True)
    assert size == (320, 180) and info["shows"] == {"left": 0, "top": 0, "width": 640, "height": 360}, info
    assert info["time_ms"] == 2000 and info["units_per_pixel_x"] == 2, info
    assert view(call, "view_frame", time_ms=2039)[0]["frame"] == 50
    info, size = view(call, "view_frame", frame=50, region={"x": 300, "y": 170, "width": 60, "height": 30}, grid=True)
    assert size == (240, 120) and info["shows"] == {"left": 300, "top": 170, "width": 60, "height": 30}, info
    assert view(call, "view_frame", frame=50, show="subtitles", max_size=100)[1] == (100, 56)
    assert "from 0 to 59" in fails(call, "view_frame", frame=60)
    assert "outside" in fails(call, "view_frame", region={"x": 700, "y": 0, "width": 10, "height": 10})

    info, size = view(call, "view_contact_sheet", from_frame=0, to_ms=2360, count=7, show="video")
    assert [frame["frame"] for frame in info["frames"]] == [0, 10, 20, 30, 39, 49, 59], info
    assert info["columns"] == 3 and size == (960, 540), (info, size)

    # The square is where it should be, to the pixel
    for frame in 0, 17, 59:
        x, y = 2 * (40 + 3 * frame), 2 * (50 + frame)
        points = [(x, y), (x - 19, y - 19), (x + 19, y + 19), (x - 21, y), (x, y + 21)]
        colors = call("pick_colors", frame=frame, show="video", points=[{"x": x, "y": y} for x, y in points])["colors"]
        assert [color["hex"] for color in colors] == ["#FE0000"] * 3 + ["#0000FF"] * 2, (frame, colors)
    assert call("pick_colors", points=[{"x": 5, "y": 1000}])["colors"][0]["error"]

    lines = call("list_lines", frames=True)["lines"]
    assert (lines[1]["first_frame"], lines[1]["last_frame"]) == (50, 99), lines[1]
    sign = call("get_rendered_bounds", ids=[lines[1]["id"], lines[2]["id"]])["lines"]
    center = (sign[0]["left"] + sign[0]["right"]) / 2, (sign[0]["top"] + sign[0]["bottom"]) / 2
    assert abs(center[0] - 320) < 4 and abs(center[1] - 180) < 8 and sign[0]["right"] - sign[0]["left"] > 80, sign
    assert call("get_rendered_bounds", ids=[lines[1]["id"]], frame=0)["lines"][0]["visible"] is False

    assert call("get_status")["video"]["current_frame"] == 0
    call.text("seek_video", frame=12)
    assert call("get_status")["video"]["current_frame"] == 12
    assert view(call, "view_frame")[0]["frame"] == 12


def test_audio(env):
    _, call = env.start(env.write("audio.ass", SCRIPT), write_audio(env.directory / "audio.wav"))
    wait_until(lambda: call("get_status")["audio"])
    assert call("get_status")["audio"]["duration_ms"] == 6000

    levels = call("get_audio_levels", from_ms=1000, to_ms=4000, step_ms=100)["levels_db"]
    assert levels == [-96] * 10 + [-9] * 10 + [-96] * 10, levels
    assert len(call("get_audio_levels", from_ms=0, to_ms=333, step_ms=100)["levels_db"]) == 4
    assert "6000 ms long" in fails(call, "get_audio_levels", from_ms=7000, to_ms=8000)

    info, size = view(call, "view_audio", from_ms=1000, to_ms=5000, width=800)
    assert size == (800, 440) and info["ms_per_pixel"] == 5, (info, size)
    assert "No video nor audio" not in call.text("stop")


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
