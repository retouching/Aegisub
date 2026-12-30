"""Check the MCP tools against a real Aegisub, which runs with a profile of its own.

Usage: mcp_app.py path/to/aegisub path/to/aegisub-mcp [test...]

On Linux it runs in Xvfb, so that no window appears.
"""

import array
import base64
import concurrent.futures
import ctypes
import json
import math
import os
import pathlib
import random
import re
import signal
import struct
import subprocess
import sys
import tempfile
import time
import wave
import zipfile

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

    def tools(self):
        return self.request("tools/list", {})["tools"]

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


def apply_matrix(m, x, y):
    w = m[6] * x + m[7] * y + m[8]
    return (m[0] * x + m[1] * y + m[2]) / w, (m[3] * x + m[4] * y + m[5]) / w


def invert_matrix(m):
    a, b, c, d, e, f, g, h, i = m
    return e * i - f * h, c * h - b * i, b * f - c * e, f * g - d * i, a * i - c * g, c * d - a * f, d * h - e * g, b * g - a * h, a * e - b * d


def write_sign_video(path, motion, frames, width=320, height=180):
    """Make a video of a gray board of 120x60 pixels with a red sign of 60x20
    pixels in its middle, in front of a gray background.

    motion gets a frame number, and returns the matrix from the board to the
    video, row by row."""
    generator = random.Random(5)
    board = [[generator.randrange(40, 220) for _ in range(20)] for _ in range(10)]
    back = [bytes(generator.randrange(40, 120) for _ in range(width // 8 + 1)) for _ in range(height // 8 + 1)]
    background = b"".join(bytes(back[y // 8][x // 8] for x in range(width)) for y in range(height))
    with open(path, "wb") as file:
        file.write(f"YUV4MPEG2 W{width} H{height} F25:1 Ip A1:1 C444\n".encode())
        for frame in range(frames):
            planes = [bytearray(background), bytearray(b"\x80" * (width * height)), bytearray(b"\x80" * (width * height))]
            matrix = motion(frame)
            inverse = invert_matrix(matrix)
            corners = [apply_matrix(matrix, x, y) for x in (0, 120) for y in (0, 60)]
            for y in range(max(0, int(min(c[1] for c in corners))), min(height, int(max(c[1] for c in corners)) + 1)):
                for x in range(max(0, int(min(c[0] for c in corners))), min(width, int(max(c[0] for c in corners)) + 1)):
                    # Average four points, so that edges are smooth
                    total = [0, 0, 0]
                    for dx, dy in ((.25, .25), (.75, .25), (.25, .75), (.75, .75)):
                        u, v = apply_matrix(inverse, x + dx, y + dy)
                        if not (0 <= u < 120 and 0 <= v < 60):
                            color = background[y * width + x], 128, 128
                        elif 30 <= u < 90 and 20 <= v < 40:
                            color = 81, 90, 240
                        else:
                            color = board[int(v) // 6][int(u) // 6], 128, 128
                        for i in range(3):
                            total[i] += color[i]
                    for i in range(3):
                        planes[i][y * width + x] = total[i] // 4
            file.write(b"FRAME\n" + b"".join(planes))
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


def write_tracks(path):
    """Make a Matroska file with two audio tracks of 1 and 2 channels, and two
    subtitle tracks, all of 2 seconds"""
    def element(id, *content):
        data = b"".join(part if isinstance(part, bytes) else part.encode() if isinstance(part, str) else part.to_bytes(4, "big") for part in content)
        return bytes.fromhex(id) + (len(data) | 1 << 56).to_bytes(8, "big") + data

    def track(number, kind, codec, language, name, *settings):
        return element("AE", element("D7", number), element("73C5", number), element("83", kind), element("86", codec),
            element("22B59C", language), element("536E", name), *settings)

    def sound(channels):
        return element("E1", element("B5", struct.pack(">d", 8000)), element("9F", channels), element("6264", 16))

    header = SCRIPT[:SCRIPT.index("Dialogue:")]
    tracks = [
        track(1, 2, "A_PCM/INT/LIT", "jpn", "Mono", sound(1)),
        track(2, 2, "A_PCM/INT/LIT", "eng", "Stereo", sound(2)),
        track(3, 17, "S_TEXT/ASS", "eng", "Dialogue", element("63A2", header)),
        track(4, 17, "S_TEXT/ASS", "eng", "Signs", element("63A2", header)),
    ]
    blocks = [element("A3", bytes([0x80 | number]), time.to_bytes(2, "big"), b"\x80", bytes(1600 * number))
        for time in range(0, 2000, 100) for number in (1, 2)]
    for number, text in ((3, "Bonjour"), (4, "PANNEAU")):
        block = element("A1", bytes([0x80 | number]), bytes(3), f"0,0,Default,,0,0,0,,{text}")
        blocks.insert(number - 3, element("A0", block, element("9B", 1000)))
    path.write_bytes(
        element("1A45DFA3", element("4286", 1), element("42F7", 1), element("42F2", 4), element("42F3", 8),
            element("4282", "matroska"), element("4287", 4), element("4285", 2))
        + element("18538067",
            element("1549A966", element("2AD7B1", 1000000), element("4489", struct.pack(">d", 2000)), element("4D80", "test"), element("5741", "test")),
            element("1654AE6B", *tracks),
            element("1F43B675", element("E7", 0), *blocks)))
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


def terminate(pid):
    """Stop a process which isn't a child of this one"""
    if sys.platform != "win32":
        return os.kill(pid, signal.SIGTERM)
    # Its files can't be removed until it has exited
    kernel32 = ctypes.WinDLL("kernel32")
    kernel32.OpenProcess.restype = ctypes.c_void_p
    process = ctypes.c_void_p(kernel32.OpenProcess(0x100000, False, pid))  # SYNCHRONIZE
    os.kill(pid, signal.SIGTERM)
    kernel32.WaitForSingleObject(process, 10000)
    kernel32.CloseHandle(process)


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

    call.text("set_selection", ids=[lines[1]["id"], lines[3]["id"]], active_id=lines[3]["id"])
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

    # Colors are those of the video, even under a line
    cover = call("draw_shape", first_frame=0, last_frame=59, style="Sign", tags="\\1c&H00FF00&",
                 shapes=[{"type": "rectangle", "x": 0, "y": 0, "width": 640, "height": 360}])["ids"][0]
    colors = [call("pick_colors", frame=0, points=[{"x": 300, "y": 300}], **show)["colors"][0]["hex"] for show in ({}, {"show": "all"})]
    assert colors == ["#0000FF", "#00FF00"], colors

    # How long it takes to draw
    whole = call("measure_rendering", first_frame=0, last_frame=59)
    assert whole["measured_frames"] == 60 and whole["frame_lasts_ms"] == 40 and whole["lines"] == 3 and whole["most_lines_in_a_frame"] == 2, whole
    assert 0 < whole["average_ms"] <= whole["slowest_ms"] and 0 <= whole["slowest_frame"] < 60, whole
    # xy-VSFilter by default on Windows
    assert whole["renderer"] == "libass" or whole["renderer"].startswith("CSRI/"), whole
    alone = call("measure_rendering", first_frame=0, last_frame=9, ids=[cover])
    assert alone["lines"] == 1 and alone["lines_per_frame"] == 1 and alone["measured_frames"] == 10, alone
    message = fails(call, "measure_rendering", first_frame=0, last_frame=9, ids=[lines[1]["id"]])
    assert "No line" in message, message
    assert "before" in fails(call, "measure_rendering", first_frame=9, last_frame=0)
    call("undo")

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


def test_no_sound(env):
    """The audio can be used without a device to play it on"""
    # Only the libraries used on Linux can be told to find no device
    env.env |= {"ALSA_CONFIG_PATH": os.devnull, "ALSOFT_DRIVERS": "none", "PULSE_SERVER": "unix:/nowhere"}
    _, call = env.start(env.write("silent.ass", SCRIPT), write_audio(env.directory / "silent.wav"))
    audio = wait_until(lambda: call("get_status")["audio"])
    assert audio["duration_ms"] == 6000 and not audio["playing"], audio
    assert call("get_audio_levels", from_ms=1900, to_ms=2100, step_ms=100)["levels_db"] == [-96, -9]
    if sys.platform == "linux":
        assert audio["can_play"] is False, audio
        assert "no audio device" in fails(call, "play", from_ms=0, to_ms=1000)
    call.text("stop")


def test_edit(env):
    _, call = env.start(env.write("edit.ass", SCRIPT))

    def texts():
        return [line["text"] for line in call("list_lines")["lines"]]

    original = call("list_lines")
    first, sign, comment, last = (line["id"] for line in original["lines"])

    # One undo step for each call, which brings back the same lines
    result = call("add_lines", after=first, lines=[
        {"start_ms": 1000, "end_ms": 2004, "text": "un\ndeux", "style": "Sign", "layer": 3, "actor": "A,B"},
        {"start_ms": 1500, "end_ms": 1600, "text": "trois", "style": "Nope", "comment": True},
    ])
    assert result["missing_styles"] == ["Nope"] and result["revision"] != original["revision"], result
    lines = call("list_lines", ids=result["ids"])["lines"]
    assert lines[0] == {
        "id": result["ids"][0], "number": 2, "start_ms": 1000, "end_ms": 2000, "text": "un\\Ndeux", "style": "Sign",
        "layer": 3, "actor": "A;B",
    }, lines
    assert lines[1]["number"] == 3 and lines[1]["comment"], lines
    assert call("get_status")["script"]["undo"] == "add lines (AI)"
    assert call("undo")["changes"] == ["add lines (AI)"]
    assert call("list_lines") == original
    assert len(texts()) == 4 and call("redo")["changes"] == ["add lines (AI)"] and len(texts()) == 6
    assert "no change left" in fails(call, "redo")
    call("undo")

    # Nothing changes when there is any problem
    assert "ends before it starts" in fails(call, "add_lines", lines=[
        {"start_ms": 0, "end_ms": 10, "text": ""}, {"start_ms": 20, "end_ms": 10, "text": ""}])
    assert "lines[0] needs end_ms" in fails(call, "add_lines", lines=[{"start_ms": 0, "text": ""}])
    assert "before it starts" in fails(call, "update_lines", changes=[
        {"ids": [first], "text": "x"}, {"ids": [last], "start_ms": 9000}])
    assert "no line with ID 99" in fails(call, "update_lines", changes=[{"ids": [first, 99], "text": "x"}])
    assert "revision is now" in fails(call, "delete_lines", ids=[first], expected_revision=original["revision"] - 1)
    assert "not both" in fails(call, "move_lines", ids=[first], before=last, after=last)
    assert call("list_lines") == original

    call("update_lines", expected_revision=original["revision"], changes=[
        {"ids": [first, last], "style": "Sign", "margin_left": 7},
        {"ids": [last], "text": "FIN", "end_ms": 9990},
    ])
    lines = call("list_lines")["lines"]
    assert [line["style"] for line in lines] == ["Sign", "Sign", "Default", "Sign"], lines
    assert lines[3]["text"] == "FIN" and lines[3]["end_ms"] == 9990 and lines[3]["margin_left"] == 7, lines
    assert "already are" in fails(call, "update_lines", changes=[{"ids": [last], "text": "FIN"}])
    call("undo")

    copies = call("duplicate_lines", ids=[last, first, first])["ids"]
    assert [line["id"] for line in call("list_lines")["lines"]] == [first, sign, comment, last, *copies]
    call("move_lines", ids=[last, sign], after=first)
    assert [line["id"] for line in call("list_lines")["lines"]] == [first, last, sign, comment, *copies]
    call("move_lines", ids=[first, last], before=first)
    call("sort_lines", by="start")
    assert [line["start_ms"] for line in call("list_lines")["lines"]] == [1000, 1000, 2000, 3000, 5000, 5000]
    assert call("undo", count=4)["changes"] == ["sort (AI)", "move lines (AI)", "move lines (AI)", "duplicate lines (AI)"]
    assert call("list_lines") == original

    parts = call("split_line", id=sign, times_ms=[2500, 3000], texts=["a", "b", "c"])["ids"]
    lines = call("list_lines", ids=parts)["lines"]
    assert parts[0] == sign and [(line["start_ms"], line["end_ms"], line["text"], line["layer"]) for line in lines] == [
        (2000, 2500, "a", 1), (2500, 3000, "b", 1), (3000, 4000, "c", 1)], lines
    assert "in order" in fails(call, "split_line", id=first, times_ms=[1500, 1500])
    assert "in order" in fails(call, "split_line", id=first, times_ms=[2000])
    call("join_lines", ids=parts, mode="karaoke")
    line = call("list_lines", ids=[sign])["lines"][0]
    assert line["text"] == "{\\k50}a{\\k50}b{\\k100}c" and line["end_ms"] == 4000 and len(texts()) == 4, line
    call("undo", count=2)

    # The active line has to change when it is deleted
    call.text("set_selection", ids=[first, sign], active_id=sign)
    call("delete_lines", ids=[sign, sign])
    assert call("get_status")["script"]["active_line"] == comment
    assert [line["id"] for line in call("list_lines", selected=True)["lines"]] == [first]
    call.text("set_selection", ids=[last])
    call("delete_lines", ids=[last])
    assert call("get_status")["script"]["active_line"] == comment
    call("delete_lines", ids=[first, comment])
    lines = call("list_lines", selected=True)["lines"]
    assert len(lines) == 1 and lines[0]["text"] == "" and texts() == [""], lines
    call("undo", count=3)
    assert call("list_lines") == original


def test_edit_frames(env):
    _, call = env.start(env.write("frames.ass", SCRIPT))
    assert "open video" in fails(call, "add_lines", lines=[{"first_frame": 1, "last_frame": 2, "text": ""}])
    env.write("ntsc.txt", "# timecode format v1\nassume 23.976024\n")
    call("open_file", path=str(env.directory / "ntsc.txt"), type="timecodes")
    for first, last in (0, 0), (1, 1), (100, 163), (30000, 30001):
        ids = call("add_lines", lines=[{"first_frame": first, "last_frame": last, "text": ""}])["ids"]
        line = call("list_lines", ids=ids, frames=True)["lines"][0]
        assert (line["first_frame"], line["last_frame"]) == (first, last), line


def test_styles(env):
    _, call = env.start(env.write("styles.ass", SCRIPT))
    sign = call("list_lines")["lines"][1]["id"]
    call("update_lines", changes=[{"ids": [sign], "text": "{\\rSign\\pos( 1,2)}a{\\rDefault}b"}])

    result = call("set_style", name="Sign", new_name="Panneau", primary_color="#102030", outline=1.5, bold=False)
    style = result["style"]
    assert not result["created"] and style["name"] == "Panneau" and style["font"] == "Arial" and style["size"] == 30, result
    assert style["primary_color"] == "&H00302010" and style["outline"] == 1.5 and not style["bold"], result
    line = call("list_lines", ids=[sign])["lines"][0]
    assert line["style"] == "Panneau" and line["text"].startswith("{\\rPanneau") and "\\rDefault" in line["text"], line

    result = call("set_style", name="Titre", copy_from="Panneau", size=60)
    assert result["created"] and result["style"]["size"] == 60 and result["style"]["primary_color"] == "&H00302010", result
    assert "already a style" in fails(call, "set_style", name="Titre", new_name="default")
    assert "no style named" in fails(call, "set_style", name="Rien", new_name="Autre")
    assert "isn't a color" in fails(call, "set_style", name="Titre", primary_color="rouge")
    assert "one of [1,3,4]" in fails(call, "set_style", name="Titre", border_style=2)

    error = fails(call, "delete_styles", names=["Titre", "Panneau"])
    assert "Lines use the style" in error, error
    call("delete_styles", names=["Panneau"], replace_with="Titre")
    line = call("list_lines", ids=[sign])["lines"][0]
    assert line["style"] == "Titre" and line["text"].startswith("{\\rTitre"), line
    assert [style["name"] for style in call("list_styles")["styles"]] == ["Default", "Titre"]
    call("undo")
    assert len(call("list_styles")["styles"]) == 3

    info = call("set_script_info", entries=[{"name": "Title"}, {"name": "PlayResX", "value": "1280"}])["info"]
    assert "Title" not in info and info["PlayResX"] == "1280", info
    assert call("get_status")["script"]["resolution"]["width"] == 1280
    assert "can't be the name" in fails(call, "set_script_info", entries=[{"name": "a:b", "value": "c"}])
    assert "several lines" in fails(call, "set_script_info", entries=[{"name": "Title", "value": "a\n[Events]"}])


def test_draw(env):
    _, call = env.start(env.write("draw.ass", SCRIPT), write_video(env.directory / "draw.y4m"))
    wait_until(lambda: call("get_status")["video"])
    first, sign = (line["id"] for line in call("list_lines")["lines"][:2])

    def text(id):
        return call("list_lines", ids=[id])["lines"][0]["text"]

    def bounds(id, frame):
        line = call("get_rendered_bounds", ids=[id], frame=frame)["lines"][0]
        return [line[side] for side in ("left", "top", "right", "bottom")]

    def near(actual, expected, tolerance=2.5):
        return all(abs(a - b) <= tolerance for a, b in zip(actual, expected, strict=True))

    def colors(frame, *points):
        result = call("pick_colors", frame=frame, show="all", points=[{"x": x, "y": y} for x, y in points])
        return [color["hex"] for color in result["colors"]]

    # Tags
    call("set_tags", ids=[first, sign], tags="\\pos(100,50)\\blur0.5\\1c&H00FF00&")
    assert text(first) == "{\\pos(100,50)\\blur0.5\\1c&H00FF00&}Bonjour, ça va ?", text(first)
    assert text(sign) == "{\\pos(100,50)\\blur0.5\\1c&H00FF00&}PANNEAU", text(sign)
    call("set_tags", ids=[sign], tags="\\move(1,2,3,4)\\t(\\fs10)\\t(0,5,\\fs20)\\c&HFF0000&", remove=["blur"])
    assert text(sign) == "{\\move(1,2,3,4)\\t(\\fs10)\\t(0,5,\\fs20)\\c&HFF0000&}PANNEAU", text(sign)
    call("set_tags", ids=[sign], remove=["\\move", "\\t", "\\c"])
    assert text(sign) == "PANNEAU", text(sign)
    assert "isn't an override tag" in fails(call, "set_tags", ids=[sign], tags="\\nope3")
    assert "Give tags" in fails(call, "set_tags", ids=[sign])

    # Positions
    geometry = call("get_line_geometry", ids=[sign])["lines"][0]
    assert geometry["position"] == {"x": 320, "y": 180} and not geometry["has_position"], geometry
    call("offset_position", ids=[sign, sign], x=10.5, y=-20)
    assert text(sign) == "{\\pos(330.5,160)}PANNEAU", text(sign)
    call("set_tags", ids=[sign], tags="\\move(0,0,10,20,100,200)\\org(5,5)\\clip(1,2,30,40)\\frz30\\fscx50")
    call("offset_position", ids=[sign], x=1, y=2)
    assert text(sign) == "{\\frz30\\fscx50\\move(1,2,11,22,100,200)\\org(6,7)\\clip(2,4,31,42)}PANNEAU", text(sign)
    geometry = call("get_line_geometry", ids=[sign])["lines"][0]
    assert geometry["move"] == {"to": {"x": 11, "y": 22}, "from_ms": 100, "to_ms": 200} and geometry["origin"] == {"x": 6, "y": 7}, geometry
    assert geometry["rotation"]["z"] == 30 and geometry["scale"] == {"x": 50, "y": 100}, geometry
    assert geometry["clip"] == {"path": "m 2 4 l 31 4 31 42 2 42", "inverse": False}, geometry
    call("set_tags", ids=[sign], tags="\\iclip(2,m 0 0 l 10 0 10 10)", remove=["\\org"])
    call("offset_position", ids=[sign], x=1, y=2)
    assert "\\iclip(2,m 2 4 l 12 4 12 14)" in text(sign), text(sign)

    # Shapes land where they should
    shape = call("draw_shape", first_frame=10, last_frame=20, style="Sign", layer=5, tags="\\1c&H00FF00&",
                 shapes=[{"type": "ellipse", "x": 200, "y": 100, "width": 120, "height": 60}])["ids"][0]
    assert near(bounds(shape, 15), [200, 100, 320, 160]), bounds(shape, 15)
    assert colors(15, (260, 130), (204, 104), (196, 130)) == ["#00FF00", "#0000FF", "#0000FF"], colors(15, (260, 130), (204, 104), (196, 130))
    assert colors(21, (260, 130)) == ["#0000FF"] and colors(9, (260, 130)) == ["#0000FF"]
    before = text(shape)
    call("draw_shape", id=shape, last_frame=30, shapes=[
        {"type": "rectangle", "x": -20, "y": 10.5, "width": 60, "height": 40},
        {"type": "polygon", "points": [400, 200, 500, 200, 450, 300]}])
    assert near(bounds(shape, 30), [0, 10.5, 500, 300]), bounds(shape, 30)
    assert "\\pos(-20,10.5)" in text(shape) and "\\1c&H00FF00&" in text(shape), text(shape)
    found = colors(30, (20, 30), (450, 230), (410, 280))
    assert found == ["#00FF00", "#00FF00", "#0000FF"], found
    call("undo")
    assert text(shape) == before
    call("draw_shape", id=shape, shapes=[{"type": "curve", "points": [100, 100, 300, 100, 300, 300, 100, 300]}])
    left, top, right, bottom = bounds(shape, 15)
    assert 70 < left < 95 and 70 < top < 95 and 305 < right < 330 and 305 < bottom < 330, bounds(shape, 15)
    assert "isn't a drawing" in fails(call, "draw_shape", id=first, shapes=[{"type": "path", "path": "m 0 0 l 1 1 2 0"}])
    assert "needs a path" in fails(call, "draw_shape", id=shape, shapes=[{"type": "path", "path": "?"}])
    assert "shapes[0] needs width" in fails(call, "set_clip", ids=[first], shapes=[{"type": "ellipse", "x": 1, "y": 2}])
    assert "two numbers" in fails(call, "set_clip", ids=[first], shapes=[{"type": "polygon", "points": [1, 2, 3, 4, 5, 6, 7]}])

    # Hide a banner behind the square, whose center is at (170, 134) on frame 15
    call("draw_shape", id=shape, shapes=[{"type": "rectangle", "x": 0, "y": 100, "width": 640, "height": 80}])
    call("set_clip", ids=[shape], inverse=True, shapes=[{"type": "polygon", "points": [150, 110, 190, 110, 190, 150, 150, 150, 140, 130]}])
    found = colors(15, (170, 130), (152, 145), (140, 105), (200, 130))
    assert found == ["#FE0000", "#FE0000", "#00FF00", "#00FF00"], found
    view(call, "view_frame", frame=15)
    call("set_clip", ids=[shape], shapes=[{"type": "rectangle", "x": 0, "y": 100, "width": 100, "height": 40}])
    assert "\\clip(0,100,100,140)" in text(shape) and "iclip" not in text(shape), text(shape)
    assert near(bounds(shape, 15), [0, 100, 100, 140]), bounds(shape, 15)


def test_perspective(env):
    _, call = env.start(env.write("perspective.ass", SCRIPT), write_video(env.directory / "perspective.y4m"))
    wait_until(lambda: call("get_status")["video"])
    corners = [(200, 100), (420, 140), (400, 250), (220, 280)]
    points = [value for corner in corners for value in corner]

    def add(*texts, **fields):
        return call("add_lines", lines=[{"first_frame": 0, "last_frame": 9, "style": "Sign", "text": text, **fields} for text in texts])["ids"]

    def bounds(id):
        line = call("get_rendered_bounds", ids=[id], frame=3)["lines"][0]
        return [line[side] for side in ("left", "top", "right", "bottom")]

    def near(actual, expected, tolerance):
        return all(abs(a - b) <= tolerance for a, b in zip(actual, expected, strict=True))

    def text(id):
        return call("list_lines", ids=[id])["lines"][0]["text"]

    # A rectangle covers the surface exactly, whatever the line had before
    for before in ("", "\\an3\\frz40\\fry20\\fax1\\org(5,6)", "\\an7\\fscx300\\fscy20\\pos(500,300)"):
        shape, = add("{" + before + "\\1c&H00FF00&\\p1}m 0 0 l 50 0 50 20 0 20")
        call("set_perspective", ids=[shape], points=points, fit="stretch")
        # Points on the diagonals, close to the corners
        center = [sum(corner[i] for corner in corners) / 4 for i in range(2)]
        inside, outside = ([{axis: center[i] + (corner[i] - center[i]) * ratio for i, axis in enumerate("xy")} for corner in corners] for ratio in (.95, 1.05))
        colors = [color["hex"] == "#00FF00" for color in call("pick_colors", frame=3, show="all", points=inside + outside)["colors"]]
        assert colors == [True] * 4 + [False] * 4, (text(shape), colors)
        assert call("undo") and call("undo")

    # So does text
    sign, large = add("HHHH", "H" * 30)
    call("set_perspective", ids=[sign, large], points=points, fit="stretch")
    assert near(bounds(sign), [202, 100, 420, 278], 5), (bounds(sign), text(sign))
    assert near(bounds(large), [202, 100, 420, 278], 5), (bounds(large), text(large))
    assert call("undo") and text(sign) == "HHHH" and text(large) == "H" * 30

    # On a surface seen from the front, the proportions of the text stay
    flat = [100, 100, 500, 100, 500, 200, 100, 200]
    original = bounds(sign)
    ratio = (original[2] - original[0]) / (original[3] - original[1])
    call("set_perspective", ids=[sign], points=flat)
    left, top, right, bottom = bounds(sign)
    assert near([top, bottom], [100, 200], 4) and near([(left + right) / 2, (right - left) / (bottom - top)], [300, ratio], ratio / 10 + 1), bounds(sign)
    assert not any(tag in text(sign) for tag in ("\\frx", "\\fry", "\\frz", "\\fax", "\\org")), text(sign)
    call("set_perspective", ids=[sign], points=flat, size=50)
    assert near(bounds(sign)[1::2], [125, 175], 4), bounds(sign)
    # Doing it again changes nothing
    before = bounds(sign)
    call("set_perspective", ids=[sign], points=flat, fit="keep")
    assert near(bounds(sign), before, 2), (before, bounds(sign))
    # If it is twice as wide as it looks, then the text has to be half as wide
    call("set_perspective", ids=[sign], points=flat, aspect_ratio=8, fit="keep")
    assert near([bounds(sign)[2] - bounds(sign)[0]], [(before[2] - before[0]) / 2], 3), (before, bounds(sign))

    # Layers stay together
    top, back = add("{\\an7\\pos(9,9)}AB", "{\\an7\\pos(9,9)\\bord4\\blur2}AB")
    call("set_perspective", ids=[back, top], points=points)
    a, b = (text(id)[text(id).index("\\pos"):].split("\\bord")[0].split("\\an7")[0] for id in (top, back))
    assert a == b, (a, b)

    # What can't be done
    moving, empty = add("{\\move(1,2,3,4)\\fad(50,50)}AB", "{\\b1}")
    result = call("set_perspective", ids=[moving], points=points)
    assert "\\move" in result["notes"][0] and "\\move" not in result["lines"][0]["text"], result
    assert "nothing to show" in fails(call, "set_perspective", ids=[sign, empty], points=points)
    assert "clockwise" in fails(call, "set_perspective", ids=[sign], points=points[2:4] + points[:2] + points[6:] + points[4:6])
    assert "clockwise" in fails(call, "set_perspective", ids=[sign], points=[0, 0, 50, 0, 100, 0, 0, 100])
    assert "too large" in fails(call, "set_perspective", ids=[large], fit="keep", points=[200, 100, 300, 140, 300, 160, 200, 250])


class Screen:
    """The screen and mouse of the virtual display, on Linux"""

    class Image(ctypes.Structure):
        _fields_ = [(name, ctypes.c_int) for name in ("width", "height", "xoffset", "format")] + [("data", ctypes.c_void_p)] + [
            (name, ctypes.c_int) for name in ("byte_order", "bitmap_unit", "bitmap_bit_order", "bitmap_pad", "depth", "bytes_per_line", "bits_per_pixel")]

    def __init__(self, env):
        self.x11 = ctypes.CDLL("libX11.so.6")
        self.test = ctypes.CDLL("libXtst.so.6")
        self.x11.XOpenDisplay.restype = ctypes.c_void_p
        self.x11.XDefaultRootWindow.restype = ctypes.c_ulong
        self.x11.XGetImage.restype = ctypes.POINTER(self.Image)
        self.display = ctypes.c_void_p(self.x11.XOpenDisplay(env.env["DISPLAY"].encode()))

    def find(self, color, size=(640, 512)):
        """Get the smallest rectangle which contains all pixels of a color, in the top left part of the screen"""
        root = ctypes.c_ulong(self.x11.XDefaultRootWindow(self.display))
        image = self.x11.XGetImage(self.display, root, 0, 0, *size, ctypes.c_ulong(0xFFFFFF), 2).contents
        assert image.bits_per_pixel == 32
        data = ctypes.string_at(image.data, image.bytes_per_line * image.height)
        pixel = bytes(reversed(color))
        found = [(i // 4 % (image.bytes_per_line // 4), i // image.bytes_per_line)
                 for i in range(0, len(data), 4) if data[i:i + 3] == pixel]
        if found:
            return tuple(function(p[axis] for p in found) for function in (min, max) for axis in (0, 1))

    def move(self, x, y):
        self.test.XTestFakeMotionEvent(self.display, -1, round(x), round(y), 0)
        self.x11.XFlush(self.display)
        time.sleep(.05)

    def button(self, down):
        self.test.XTestFakeButtonEvent(self.display, 1, down, 0)
        self.x11.XFlush(self.display)
        time.sleep(.05)

    def drag(self, start, end):
        self.move(*start)
        self.button(True)
        self.move((start[0] + end[0]) / 2, (start[1] + end[1]) / 2)
        self.move(*end)
        self.button(False)


class SignVideo:
    """Aegisub with the video of a board, which was tracked"""

    def __init__(self, env, motion, frames, reference, model):
        self.motion = motion
        self.frames = frames
        _, self.call = env.start(env.write("track.ass", SCRIPT), write_sign_video(env.directory / "track.y4m", motion, frames))
        wait_until(lambda: self.call("get_status")["video"])
        outline = [value for point in self.at(reference, (3, 3), (117, 3), (117, 57), (3, 57)) for value in point]
        self.track = self.call("track_region", points=outline, model=model, frame=reference, first_frame=0, last_frame=frames - 1, name="Board")
        assert self.track["state"] == "done" and (self.track["first_frame"], self.track["last_frame"]) == (0, frames - 1), self.track
        assert self.track["lowest_confidence"] > .9 and "warning" not in self.track and "frames_to_check" not in self.track, self.track

        # Cover the red sign, in the frame it was tracked from
        corners = self.at(reference, (30, 20), (90, 20), (90, 40), (30, 40))
        self.cover = self.call(
            "draw_shape", first_frame=0, last_frame=frames - 1, style="Sign", tags="\\1c&H00FF00&",
            shapes=[{"type": "polygon", "points": [value for point in corners for value in point]}])["ids"][0]

    def at(self, frame, *points):
        """Get where points of the board are, in the script's coordinates"""
        return [tuple(2 * value for value in apply_matrix(self.motion(frame), *point)) for point in points]

    def text(self, id):
        return self.call("list_lines", ids=[id])["lines"][0]["text"]

    def bounds(self, id, frame):
        line = self.call("get_rendered_bounds", ids=[id], frame=frame)["lines"][0]
        return [line[side] for side in ("left", "top", "right", "bottom")]

    def apply(self, id, **options):
        """Have a line follow the board, and get its copies"""
        result = self.call("apply_track", id=self.track["id"], ids=[id], **options)
        assert "notes" not in result, result
        copies = range(result["lines"][0]["first_copy_id"], result["lines"][0]["last_copy_id"] + 1)
        return [line for line in self.call("list_lines", limit=500, type="dialogue", frames=True)["lines"] if line["id"] in copies]

    def check_cover(self, frames=None, tolerance=1.5):
        """Check that something green is exactly on the red sign"""
        for frame in frames or range(self.frames):
            inside = self.at(frame, *((x, y) for x in (30 + tolerance, 60, 90 - tolerance) for y in (20 + tolerance, 30, 40 - tolerance)))
            outside = self.at(frame, *((x, y) for x in (30 - tolerance, 90 + tolerance) for y in (22, 38)),
                              *((x, y) for x in (33, 87) for y in (20 - tolerance, 40 + tolerance)))
            result = self.call("pick_colors", frame=frame, show="all", points=[{"x": x, "y": y} for x, y in inside + outside])
            green = [int(color["hex"][3:5], 16) > 170 and int(color["hex"][1:3], 16) < 90 for color in result["colors"]]
            assert green == [True] * len(inside) + [False] * len(outside), (frame, result)


def similarity(scale, angle, x, y):
    """Get the matrix which puts the center of the board somewhere"""
    c, s = scale * math.cos(math.radians(angle)), scale * math.sin(math.radians(angle))
    return c, -s, x - 60 * c + 30 * s, s, c, y - 60 * s - 30 * c, 0, 0, 1


def test_track(env):
    reference = 5
    video = SignVideo(env, lambda frame: similarity(1 + .02 * frame, 1.5 * frame, 110 + 3.3 * frame, 80 + 1.2 * frame), 25, reference, "similarity")
    call, id = video.call, video.track["id"]
    for entry in call("get_track", id=id, count=100)["frames"]:
        frame = entry["frame"]
        (x, y), = video.at(frame, (60, 30))
        assert math.dist((entry["x"], entry["y"]), (x, y)) < .1, (entry, x, y)
        assert abs(entry["rotation"] + 1.5 * (frame - reference)) < .1, entry
        assert abs(entry["scale"] - (1 + .02 * frame) / (1 + .02 * reference)) < .002, entry
    info, size = view(call, "view_track", id=id)
    assert info == {"id": id, "frames": "0, 3, 6, 9, 12, 15, 18, 21, 24"} and max(size) > 1000, (info, size)

    before = call("get_status")["script"]["lines"]
    copies = video.apply(video.cover)
    # It gets larger and turns steadily enough for each to last several frames
    assert 1 < len(copies) < 15 and "\\t(" in copies[0]["text"] and "\\move(" in copies[0]["text"], copies
    assert [line["first_frame"] for line in copies] == [0] + [line["last_frame"] + 1 for line in copies[:-1]] and copies[-1]["last_frame"] == 24, copies
    assert call("list_lines", ids=[video.cover])["lines"][0]["comment"]
    video.check_cover()
    # Again, which replaces the copies
    call("smooth_track", id=id, frames=5)
    copies = video.apply(video.cover, use_move=False)
    assert [line["first_frame"] for line in copies] == list(range(25)), copies
    assert call("get_status")["script"]["lines"] == before + 25
    video.check_cover()
    call("undo")
    call("undo")
    assert call("get_status")["script"]["lines"] == before

    # As points of a drawing rather than with tags
    copies = video.apply(video.cover, bend=True)
    assert "\\frz" not in copies[20]["text"] and "\\fscx" not in copies[20]["text"], copies[20]
    video.check_cover()
    call("undo")

    # Corrections
    call("smooth_track", id=id, frames=0)
    assert "as many" in fails(call, "correct_track", id=id, frame=12, points=[1, 2])
    assert "how much" in fails(call, "correct_track", id=id, frame=12)
    result = call("correct_track", id=id, frame=12, move_x=10, move_y=-6)
    assert result["corrected_in_frames"] == "12" and result["state"] == "done", result
    x, y = video.at(12, (60, 30))[0]
    entry = call("get_track", id=id, from_frame=12, to_frame=12)["frames"][0]
    assert math.dist((entry["x"], entry["y"]), (x + 10, y - 6)) < .2, (entry, x, y)
    points = [value for point in video.at(12, (3, 3), (117, 3), (117, 57), (3, 57)) for value in point]
    call("correct_track", id=id, frame=12, points=points)
    for entry in call("get_track", id=id, count=100)["frames"]:
        assert math.dist((entry["x"], entry["y"]), video.at(entry["frame"], (60, 30))[0]) < .2, entry

    # Only some of the frames of the line
    points = [value for point in video.at(8, (10, 10), (110, 10), (110, 50), (10, 50)) for value in point]
    part = call("track_region", points=points, exclude=[[0, 0, 5, 0, 5, 5]], frame=8, first_frame=6, last_frame=12)["id"]
    result = call("apply_track", id=part, ids=[video.cover], placed_frame=reference + 1, keep_original=False, use_move=False)
    assert result["lines"][0]["copies"] == 7 and "only are in those" in result["notes"][0], result
    call("undo")
    result = call("apply_track", id=part, ids=[video.cover], placed_frame=reference + 1)
    assert "was made from" in fails(call, "apply_track", id=part, ids=[result["lines"][0]["first_copy_id"]])
    call("undo")
    assert "placed_frame" in fails(call, "apply_track", id=part, ids=[video.cover], placed_frame=20)
    call.text("delete_track", id=part)
    assert "no track" in fails(call, "get_track", id=part)
    assert [track["id"] for track in call("list_tracks")["tracks"]] == [id]

    # Points instead of a region, with a clip which bends too
    points = [value for point in video.at(reference, *((x, y) for x in (18, 60, 102) for y in (10, 50))) for value in point]
    points = call("track_points", points=points, frame=reference, first_frame=0, last_frame=24)
    assert points["kind"] == "points" and points["state"] == "done" and points["last_frame"] == 24, points
    frames = call("get_track", id=points["id"], count=100)["frames"]
    for entry in frames:
        for i, expected in enumerate(video.at(entry["frame"], *((x, y) for x in (18, 60, 102) for y in (10, 50)))):
            assert math.dist(entry["points"][2 * i:2 * i + 2], expected) < .5, (entry, expected)
    view(call, "view_track", id=points["id"], frames=[0, 24], zoom=False, show="all")
    wide = call("draw_shape", first_frame=0, last_frame=24, style="Sign", tags="\\1c&H00FF00&",
                shapes=[{"type": "rectangle", "x": 0, "y": 0, "width": 640, "height": 360}])["ids"][0]
    corners = video.at(reference, (30, 20), (90, 20), (90, 40), (30, 40))
    call("set_clip", ids=[wide], shapes=[{"type": "polygon", "points": [value for point in corners for value in point]}])
    call("update_lines", changes=[{"ids": [video.cover], "comment": True}])
    result = call("apply_track", id=points["id"], ids=[wide], model="position")
    assert result["lines"][0]["copies"] == 25 and "notes" not in result, result
    video.check_cover(range(3, 9))

    # Text which is quick to draw, and nothing outside of the video
    x, y = video.at(reference, (60, 30))[0]
    add = lambda text: call("add_lines", lines=[{"first_frame": 0, "last_frame": 24, "style": "Sign", "text": text}])["ids"][0]
    sign = add("{\\an5\\pos(%g,%g)\\fs20\\bord0\\shad0}A B\\NC  D" % (x, y))
    slow = video.apply(sign, tolerance=2)
    light = video.apply(sign, tolerance=2, light=True)
    assert len(light) >= len(slow) and any("\\t(" in line["text"] for line in slow), (slow, light)
    assert any("\\t(" not in line["text"] and line["last_frame"] > line["first_frame"] for line in light), light
    assert light[0]["text"].endswith("}A\\hB\\NC  D"), light[0]
    def edges(lines):
        return [video.bounds(next(line["id"] for line in lines if line["first_frame"] <= frame <= line["last_frame"]), frame) for frame in (0, 12, 24)]
    found, expected = edges(light), edges(video.apply(sign, use_move=False))
    assert all(abs(i - j) <= 4 for a, b in zip(found, expected) for i, j in zip(a, b)), (found, expected)
    leaving = add("{\\an5\\pos(%g,%g)\\fs20\\bord0\\shad0}A" % (x + 330, y))
    result = call("apply_track", id=id, ids=[leaving])
    assert "outside of the video" in result["notes"][0], result
    away = add("{\\an5\\pos(-2000,-2000)}A")
    assert "outside of the video" in fails(call, "apply_track", id=id, ids=[away])
    texts = [add("{\\an5\\pos(%g,%g)\\fs20}A" % (x, y + i)) for i in range(10)]
    assert any("light" in note for note in call("apply_track", id=id, ids=texts)["notes"])
    assert "notes" not in call("apply_track", id=id, ids=texts, light=True)

    # What can't be tracked
    result = call("track_region", region={"x": 20, "y": 300, "width": 40, "height": 40}, frame=0, first_frame=0, last_frame=3)
    assert result["state"] == "done", result
    assert "outside" in fails(call, "track_region", region={"x": 700, "y": 0, "width": 40, "height": 40}, frame=0, first_frame=0, last_frame=3)
    assert "too small" in fails(call, "track_region", region={"x": 70, "y": 0, "width": 4, "height": 40}, frame=0, first_frame=0, last_frame=3)
    assert "either" in fails(call, "track_region", frame=0, first_frame=0, last_frame=3)
    assert "line_id" in fails(call, "track_region", region={"x": 70, "y": 0, "width": 40, "height": 40}, frame=0)
    assert "isn't within" in fails(call, "track_points", points=[100, 100], frame=9, first_frame=0, last_frame=3)


def test_place_track(env):
    # The board goes straight, then faster
    def motion(frame):
        return similarity(1.2, 0, 90 + 2 * frame + max(0, frame - 10) * 3, 70 + frame)
    video = SignVideo(env, motion, 21, 0, "similarity")
    call = video.call
    def corners(frame):
        return [value for point in video.at(frame, (0, 0), (120, 0), (120, 60), (0, 60)) for value in point]

    track = call("place_track", name="Board", positions=[{"frame": frame, "points": corners(frame)} for frame in (0, 20, 10)])
    assert track["by_hand"] and track["kind"] == "region" and track["given_in_frames"] == "0, 10, 20" and "mean_confidence" not in track, track
    frames = call("get_track", id=track["id"], count=100)["frames"]
    assert [entry["frame"] for entry in frames] == list(range(21)) and not any("guessed" in entry for entry in frames), frames
    for entry in frames:
        assert math.dist((entry["x"], entry["y"]), video.at(entry["frame"], (60, 30))[0]) < .1, entry
    video.track = track
    assert len(video.apply(video.cover)) <= 21
    video.check_cover()
    # It isn't followed from a correction, which can also make it longer
    call("correct_track", id=track["id"], frame=5, move_x=10)
    xs = [entry["x"] for entry in call("get_track", id=track["id"], from_frame=4, to_frame=11, count=100)["frames"]]
    assert abs(xs[1] - frames[5]["x"] - 10) < .1 and abs(xs[0] - frames[4]["x"] - 8) < .1 and abs(xs[7] - frames[11]["x"]) < .1, (xs, frames)

    # Something whose shape changes passes in front of a line which stays there
    call("delete_lines", ids=[line["id"] for line in call("list_lines")["lines"]])
    line = call("draw_shape", first_frame=0, last_frame=20, tags="\\1c&H00FF00&",
                shapes=[{"type": "rectangle", "x": 100, "y": 100, "width": 400, "height": 100}])["ids"][0]
    def outline(x, height):
        return [x, 50, x + 40, 50, x + 40, 100 + height, x + 20, 80 + height, x, 100 + height]
    passing = call("place_track", positions=[{"frame": 4, "points": outline(-60, 60)}, {"frame": 16, "points": outline(660, 120)}])
    assert passing["kind"] == "points", passing
    def is_green(frame, x, y):
        color = call("pick_colors", frame=frame, show="all", points=[{"x": x, "y": y}])["colors"][0]["hex"]
        return int(color[3:5], 16) > 170 and int(color[1:3], 16) < 90
    result = call("apply_track", ids=[line], behind=[passing["id"]])["lines"][0]
    # It is out of the picture in the first and last ones
    assert 10 < result["copies"] < 16, result
    assert is_green(3, 320, 150) and is_green(18, 320, 150)
    # At 300, 90 lower than its top
    assert [is_green(10, x, 150) for x in (295, 305, 335, 345)] == [True, False, False, True]
    assert [is_green(10, 320, y) for y in (165, 175)] == [False, True] and not is_green(10, 303, 185)
    view(call, "view_track", id=passing["id"], frames=[10], zoom=False, show="all")
    # Two of them which overlap, then the other way around
    other = call("place_track", positions=[{"frame": frame, "points": [320, 60, 320, 160, 420, 160, 420, 60]} for frame in (0, 20)])["id"]
    call("apply_track", ids=[line], behind=[passing["id"], other])
    assert [is_green(10, x, 150) for x in (295, 305, 330, 345, 415, 425)] == [True, False, False, False, False, True]
    assert call("apply_track", ids=[line], inside=[passing["id"]])["lines"][0]["copies"] <= 13
    assert [is_green(10, x, 150) for x in (295, 305, 335, 345)] == [False, True, True, False] and not is_green(0, 320, 150)

    # Drawings which stay for a few frames, and don't have as many points
    held = call("place_track", hold=True, last_frame=15, positions=[
        {"frame": 5, "points": [150, 90, 250, 90, 250, 210, 150, 210]},
        {"frame": 8, "points": [250, 90, 350, 90, 350, 210, 300, 230, 250, 210]},
        {"frame": 11, "points": [350, 90, 450, 90, 400, 400]}])
    assert held["hold"] and held["kind"] == "points" and held["first_frame"] == 5 and held["last_frame"] == 15, held
    # A line for each drawing, and one before and after them
    assert call("apply_track", ids=[line], behind=[held["id"]])["lines"][0]["copies"] == 5
    for frame, hidden in ((4, None), (5, 200), (7, 200), (8, 300), (10, 300), (11, 400), (15, 400), (16, None)):
        assert [x for x in (200, 300, 400) if not is_green(frame, x, 150)] == ([hidden] if hidden else []), frame
    call("correct_track", id=held["id"], frame=13, points=[150, 90, 250, 90, 200, 400])
    call("apply_track", ids=[line], behind=[held["id"]])
    assert is_green(12, 200, 150) and not is_green(13, 200, 150) and not is_green(14, 200, 150)
    still = call("place_track", hold=True, last_frame=15, positions=[{"frame": 5, "points": [150, 90, 250, 90, 200, 400]}])
    assert still["first_frame"] == 5 and still["last_frame"] == 15, still
    assert "at least two" in fails(call, "place_track", positions=[{"frame": 5, "points": [5, 5]}])
    assert "Without hold" in fails(call, "place_track", last_frame=9, positions=[{"frame": frame, "points": [5, 5]} for frame in (0, 5)])
    assert "after last_frame" in fails(call, "place_track", hold=True, last_frame=3, positions=[{"frame": frame, "points": [5, 5]} for frame in (0, 5)])

    assert "either" in fails(call, "apply_track", ids=[line], inside=[other], behind=[other])
    assert "behind or inside" in fails(call, "apply_track", ids=[line])
    point = call("place_track", positions=[{"frame": 0, "points": [5, 5]}, {"frame": 9, "points": [50, 5]}])["id"]
    assert "no outline" in fails(call, "apply_track", ids=[line], behind=[point])
    # Three corners in a row aren't those of something flat
    assert call("place_track", positions=[{"frame": frame, "points": [0, 0, 50, 0, 90, 0, 50, 40]} for frame in (0, 9)])["kind"] == "points"
    assert "same ones" in fails(call, "place_track", positions=[{"frame": 0, "points": [5, 5]}, {"frame": 9, "points": [50, 5, 6, 6]}])
    assert "twice" in fails(call, "place_track", positions=[{"frame": 0, "points": [5, 5]}, {"frame": 0, "points": [50, 5]}])


def test_show_track(env):
    video = SignVideo(env, lambda frame: similarity(1, 0, 80 + 3 * frame, 60 + frame), 25, 0, "perspective")
    call, id = video.call, video.track["id"]
    def outline(frame):
        points = call("get_track", id=id, from_frame=frame, to_frame=frame)["frames"][0]["outline"]
        return list(zip(points[::2], points[1::2]))
    def near(found, expected, tolerance):
        return all(math.dist(a, b) < tolerance for a, b in zip(found, expected))

    assert call("show_track", id=id)["window_frame"] == 0
    assert "No track" in call.text("show_track", id=id, show=False)
    call("show_track", id=id)
    if sys.platform == "linux":
        screen = Screen(env)
        green = 0, 255, 80
        wait_until(lambda: screen.find(green))
        call.text("seek_video", frame=10)
        time.sleep(.5)
        left, top, right, bottom = screen.find(green)
        before = outline(10)
        zoom = (right - left) / (before[1][0] - before[0][0])
        assert abs((bottom - top) / (before[2][1] - before[1][1]) - zoom) < .02, (left, top, right, bottom)

        # Only one corner moves
        screen.drag((right - 1, bottom - 1), (right + 9, bottom + 5))
        wait_until(lambda: call("get_track", id=id, count=0).get("corrected_in_frames") == "10")
        found = outline(10)
        corner = before[2][0] + 10 / zoom, before[2][1] + 6 / zoom
        assert near(found, [before[0], before[1], corner, before[3]], .5), (before, found)
        # All of it
        center = (left + right) / 2, (top + bottom) / 2
        screen.drag(center, (center[0] - 12, center[1] + 8))
        moved = [(x - 12 / zoom, y + 8 / zoom) for x, y in found]
        wait_until(lambda: near(outline(10), moved, .5))
        # Nothing, and then the other lines aren't deselected either
        screen.drag((right + 30, bottom + 30), (right + 40, bottom + 30))
        assert near(outline(10), moved, .5)
        # Back where it was, which is then followed in the other frames
        call("correct_track", id=id, frame=10, points=[value for point in before for value in point])

    # Correct it while it is followed
    other = env.connect()
    points = [value for point in video.at(0, (3, 3), (117, 3), (117, 57), (3, 57)) for value in point]
    with concurrent.futures.ThreadPoolExecutor(1) as executor:
        running = executor.submit(call, "track_region", points=points, model="similarity", frame=0, first_frame=0, last_frame=24)
        wait_until(lambda: len(other("list_tracks")["tracks"]) == 2)
        id = other("list_tracks")["tracks"][1]["id"]
        for frame in 20, 10, 0:
            points = [value for point in video.at(frame, (3, 3), (117, 3), (117, 57), (3, 57)) for value in point]
            other("correct_track", id=id, frame=frame, points=points)
        running.result()
    result = call("get_track", id=id, count=100)
    assert result["state"] == "done" and result["corrected_in_frames"] == "10, 20", result
    assert [entry["frame"] for entry in result["frames"]] == list(range(25)), result
    for entry in result["frames"]:
        assert math.dist((entry["x"], entry["y"]), video.at(entry["frame"], (60, 30))[0]) < .1, entry

    # The one which is shown goes away
    call("show_track", id=id)
    call.text("delete_track", id=id)
    call.text("delete_track", id=video.track["id"])
    call.text("seek_video", frame=3)
    assert "no track" in fails(call, "show_track", id=id)


def test_track_perspective(env):
    def motion(frame):
        # The right side comes closer, and the board turns
        c, s = math.cos(frame * .012), math.sin(frame * .012)
        return c, -s + .1, 90 + 2 * frame, s, c, 50 + frame, -.00006 * frame, .00004 * frame, 1

    reference = 3
    video = SignVideo(env, motion, 25, reference, "perspective")
    call = video.call
    for entry in call("get_track", id=video.track["id"], count=100)["frames"]:
        corners = video.at(entry["frame"], (3, 3), (117, 3), (117, 57), (3, 57))
        for i, corner in enumerate(corners):
            assert math.dist(entry["outline"][2 * i:2 * i + 2], corner) < .5, (entry, corners)
    video.apply(video.cover)
    video.check_cover()
    call("undo")

    # The shear depends on the alignment, which must not change where it goes
    x, y = video.at(reference, (60, 30))[0]
    centered, top = (call("add_lines", lines=[{
        "first_frame": 0, "last_frame": 24, "style": "Sign", "text": "{\\an%d\\pos(%g,%g)}HHHH" % (alignment, x, y)
    }])["ids"][0] for alignment in (5, 7))
    a, b = video.bounds(centered, reference), video.bounds(top, reference)
    call("offset_position", ids=[top], x=a[0] - b[0], y=a[1] - b[1])
    a, b = (next(line["id"] for line in video.apply(id) if line["last_frame"] == 24) for id in (centered, top))
    assert "\\fax" in video.text(a) and "\\org" in video.text(a), video.text(a)
    a, b = video.bounds(a, 24), video.bounds(b, 24)
    assert max(abs(i - j) for i, j in zip(a, b)) <= 2.5, (a, b)


def test_track_tags(env):
    # A line of 25 frames, which starts at 380 ms
    reference, step = 0, 40
    video = SignVideo(env, lambda frame: (1, 0, 60 + 2 * frame + (frame % 2) * .5, 0, 1, 50 + frame, 0, 0, 1), 40, reference, "position")
    call = video.call

    def add(text, **fields):
        return call("add_lines", lines=[{"first_frame": 10, "last_frame": 34, "style": "Sign", "text": text, **fields}])["ids"][0]

    def follow(text, **options):
        copies = video.apply(add(text), **options)
        assert [line["first_frame"] for line in copies] == list(range(10, 35)), copies
        return [line["text"] for line in copies]

    assert follow("{\\pos(100,50)}A")[:3] == ["{\\pos(140,70)}A", "{\\pos(145,72)}A", "{\\pos(148,74)}A"]
    moving = video.apply(add("{\\pos(100,50)}A"), tolerance=1.2)
    assert [line["text"] for line in moving] == ["{\\move(140,70,236,118,20,980)}A"], moving
    assert follow("{\\move(0,0,100,0)\\clip(10,20,30,40)}A")[24] == "{\\pos(234,68)\\clip(146,88,166,108)}A"
    assert follow("{\\pos(1,2)\\iclip(2,m 0 0 l 20 0 20 20)}A{comment}B", move_clip=False)[24] == "{\\pos(137,70)\\iclip(2,m 0 0 l 20 0 20 20)}A{comment}B"
    faded = follow("{\\fad(200,300)\\pos(100,50)}A")
    assert faded[1] == "{\\pos(145,72)\\fade(255,0,255,-40,160,660,960)}A" and "fade" not in faded[10], faded
    turning = follow("{\\pos(100,50)\\t(\\fscx200\\1c&HFF&)\\t(100,300,2,\\frz90)\\bord2}A{\\r\\fscx50}B{\\frz10}C")
    assert turning[6] == "{\\pos(164,82)\\fscx126\\frz57.6\\bord2\\t(-240,760,\\1c&HFF&)}A{\\r\\fscx50}B{\\frz10}C", turning[6]

    # The copies look like the line would at the same place
    grid = [{"x": x, "y": y} for x in range(150, 400, 11) for y in range(120, 200, 27)]
    call("update_lines", changes=[{"ids": [line["id"] for line in call("list_lines", type="dialogue")["lines"]], "comment": True}])
    for text in (
        "{\\pos(200,130)\\fs60\\k20}MM{\\kf30}HH{\\ko40\\bord4\\3c&HFF00FF&}WW",
        "{\\an5\\pos(200,130)\\fs60\\fad(300,300)\\t(0,600,\\1c&HFF0000&\\fscx150)\\t(200,900,.5,\\bord8\\frz40)}MMHH",
        "{\\pos(200,130)\\fs60\\org(100,300)\\frx30\\fry-20\\frz10\\fax.2\\fscx80}MM{\\fscy150}HH{\\r\\fs50\\shad5}WW",
        "{\\pos(200,130)\\fs60\\t(\\clip(200,120,300,200))\\fade(0,128,255,0,400,500,900)}MMHH",
    ):
        line = add(text)
        def look(frame):
            return [color["hex"] for color in call("pick_colors", frame=frame, points=grid, show="subtitles")["colors"]]
        frames = range(10, 35, 6)
        copies = video.apply(line)
        found = [look(frame) for frame in frames]
        call("undo")
        assert len(set(map(tuple, found))) > 1, text
        for frame, colors in zip(frames, found):
            (x, y), (left, top) = video.at(frame, (0, 0))[0], video.at(0, (0, 0))[0]
            call("offset_position", ids=[line], x=x - left, y=y - top)
            expected = look(frame)
            different = sum(max(abs(int(a[i:i + 2], 16) - int(b[i:i + 2], 16)) for i in (1, 3, 5)) > 24 for a, b in zip(colors, expected))
            assert different <= 1, (text, frame, different, next(copy["text"] for copy in copies if copy["first_frame"] == frame))
            call("undo")
        call("update_lines", changes=[{"ids": [line], "comment": True}])


MACROS = r"""
script_name = "Test macros"
aegisub.register_macro("Test/Append", "Add some text", function(subs, selected, active)
    local button, values = aegisub.dialog.display({
        {class="label", label="Text to add", x=0, y=0},
        {class="edit", name="text", value="!", hint="Goes at the end", x=1, y=0},
        {class="intedit", name="times", value=1, min=1, max=3, x=1, y=1},
        {class="floatedit", name="scale", value=1.5, x=1, y=2},
        {class="dropdown", name="where", items={"end", "start"}, value="end", x=1, y=3},
        {class="checkbox", name="upper", label="Uppercase", value=false, x=1, y=4},
        {class="color", name="color", value="#FF0000", x=1, y=5},
    }, {"Append", "Stop"}, {ok="Append", cancel="Stop"})
    if not button then aegisub.cancel() end
    aegisub.log("scale %g color %s\n", values.scale, values.color)
    for _, i in ipairs(selected) do
        local line = subs[i]
        local added = values.text:rep(values.times)
        if values.upper then added = added:upper() end
        line.text = values.where == "end" and line.text .. added or added .. line.text
        subs[i] = line
    end
    aegisub.set_undo_point("append")
    if values.times == 3 then
        -- Answered with the default buttons
        local ok, more = aegisub.dialog.display({{class="textbox", name="more", x=0, y=0, width=5, height=5}})
        if ok then aegisub.log(more.more .. "\n") end
    end
    return {selected[1]}, selected[1]
end, function(subs, selected) return #selected < 3 end)
aegisub.register_macro("Test/Error", "", function() aegisub.log("before\n") error("something is wrong") end)
aegisub.register_macro("Test/Files", "", function(subs)
    aegisub.log("%s|", aegisub.dialog.open("Which one?", "", "", "Text (*.txt)|*.txt", false, true))
    aegisub.log("%s|", table.concat(aegisub.dialog.open("Which ones?", "", "", "*.*", true, false), "+"))
    aegisub.log("%s", aegisub.dialog.save("Where to?", "", "a.txt", "*.*"))
end)
aegisub.register_filter("Shout", "", 1, function(subs)
    aegisub.log("shouting")
    for i = 1, #subs do
        local line = subs[i]
        if line.class == "dialogue" then
            line.text = line.text:upper()
            subs[i] = line
        end
    end
end)
aegisub.register_filter("Broken", "", 1, function() error("no luck") end)
aegisub.register_filter("Curious", "", 1, function() aegisub.dialog.display({}) end)
"""


def test_commands(env):
    # Scripts are loaded from the profile
    scripts = env.directory / "user/automation/autoload"
    scripts.mkdir(parents=True)
    (scripts / "test.lua").write_text(MACROS)
    video = write_video(env.directory / "video.y4m")
    _, call = env.start(env.write("commands.ass", SCRIPT), video)
    wait_until(lambda: call("get_status")["video"])

    commands = {command["name"]: command for command in call("list_commands")["commands"]}
    assert len(commands) > 200 and not any(name.startswith(("recent/", "automation/")) for name in commands), len(commands)
    tools = {tool["name"] for tool in call.tools()}
    for name, command in commands.items():
        assert command["description"] or name.startswith("app/"), command
        for tool in re.findall(r"[a-z]+(?:_[a-z]+)+", command.get("use_instead", "")):
            assert tool in tools, command
    assert commands["video/frame/next"].keys() == {"name", "description"}, commands["video/frame/next"]
    assert commands["audio/view/spectrum"]["active"] in (True, False)
    assert commands["audio/close"]["available"] is False
    assert [command["name"] for command in call("list_commands", search="Snap SCENE")["commands"]] == ["time/snap/scene", "tool/time/postprocess"]
    assert "No command" in fails(call, "list_commands", search="gibberish")

    first, sign, comment, last = (line["id"] for line in call("list_lines")["lines"])
    assert call("run_command", name="video/frame/next")["frame"] == 1
    result = call("run_command", name="time/snap/start_video", ids=[sign, last], active_id=last)
    assert result["script_changed"] and result["selected_ids"] == [sign, last] and result["active_id"] == last, result
    assert {call("list_lines", ids=[id])["lines"][0]["start_ms"] for id in (sign, last)} != {2000, 5000}
    call("undo")
    result = call("run_command", name="edit/line/join/concatenate", ids=[first, sign])
    assert len(call("list_lines")["lines"]) == 3, result
    call("undo")
    assert call("run_command", name="video/aspect/custom", value="16:9")["active"]
    assert "0.5 and 5" in fails(call, "run_command", name="video/aspect/custom", value="1:9")
    assert "doesn't take" in fails(call, "run_command", name="video/aspect/default", value="16:9")
    assert "shift_times" in fails(call, "run_command", name="time/shift")
    assert "Only the user" in fails(call, "run_command", name="app/exit")
    assert "Only the user" in fails(call, "run_command", name="tool/styling_assistant/commit")
    assert "run_macro" in fails(call, "run_command", name="automation/lua/x")
    assert "list_commands" in fails(call, "run_command", name="gibberish")
    assert "can't be used now" in fails(call, "run_command", name="audio/close")
    assert "selected ones" in fails(call, "run_command", name="video/frame/next", ids=[first], active_id=last)

    # Macros
    (scripts / "broken.lua").write_text("this isn't Lua")
    result = call.raw("run_command", name="am/reload/autoload")
    assert "failed to load" in result[1]["text"], result
    result = call("list_macros")
    macros = {macro["title"]: macro for macro in result["macros"]}
    assert macros["Test/Append"] == {
        "name": "automation/lua/test/Test/Append", "title": "Test/Append", "description": "Add some text", "script": "test.lua"
    }, macros["Test/Append"]
    assert any("broken.lua" in script for script in result["scripts_with_errors"]), result
    assert len(call("list_macros", search="test append")["macros"]) == 1

    before = call("get_status")["script"]["revision"]
    result = call("run_macro", name="Test/Append", ids=[first, sign])
    assert result["dialog"] == {"buttons": ["Append", "Stop"], "controls": [
        {"type": "label", "text": "Text to add", "row": 0},
        {"name": "text", "type": "text", "value": "!", "hint": "Goes at the end", "row": 0},
        {"name": "times", "type": "integer", "value": 1, "min": 1, "max": 3, "row": 1},
        {"name": "scale", "type": "number", "value": 1.5, "row": 2},
        {"name": "where", "type": "choice", "value": "end", "choices": ["end", "start"], "row": 3},
        {"name": "upper", "type": "checkbox", "text": "Uppercase", "value": False, "row": 4},
        {"name": "color", "type": "color", "value": "#FF0000", "row": 5},
    ]}, result
    assert not result["script_changed"] and result["revision"] == before and "to it in dialogs" in result["next_step"], result

    result = call("run_macro", name=macros["Test/Append"]["name"], dialogs=[{"values": {"text": "é", "times": 2, "upper": False, "scale": 2, "color": "#00ff00"}}])
    assert result["script_changed"] and result["log"] == "scale 2 color #00FF00" and "dialog" not in result, result
    assert result["selected_ids"] == [first] and [line["text"][-2:] for line in call("list_lines", ids=[first, sign])["lines"]] == ["éé", "éé"], result
    call("undo")
    assert call("get_status")["script"]["revision"] == before and not call("list_lines", ids=[sign])["lines"][0]["text"].endswith("é")

    # Several dialogs
    three = {"values": {"times": 3, "where": "start"}, "button": "Append"}
    result = call("run_macro", name="Test/Append", ids=[first], dialogs=[three])
    assert result["dialog"]["buttons"] == ["OK", "Cancel"] and "the same 1 dialogs" in result["next_step"] and not result["script_changed"], result
    result = call("run_macro", name="Test/Append", dialogs=[three, {"values": {"more": "a\nb"}}, {}])
    assert result["log"].endswith("a\nb") and result["script_changed"] and "only 2 dialogs" in result["note"], result
    call("undo")
    result = call("run_macro", name="Test/Append", dialogs=[{"button": "Stop"}])
    assert not result["script_changed"] and "dialog" not in result, result
    for values, message in (({"times": 4}, "between 1 and 3"), ({"times": 1.5}, "integer"), ({"where": "middle"}, "end, start"),
                            ({"upper": 1}, "true or false"), ({"color": "x"}, "a color"), ({"nothing": 1}, "no control")):
        result = call("run_macro", name="Test/Append", dialogs=[{"values": values}])
        assert message in result["error"] and result["dialog"]["buttons"] and not result["script_changed"], result
    assert "no button" in call("run_macro", name="Test/Append", dialogs=[{"button": "Other"}])["error"]
    assert "can't be used with" in fails(call, "run_macro", name="Test/Append", ids=[first, sign, last])

    error = fails(call, "run_macro", name="Test/Error")
    assert "something is wrong" in error and "before" in error, error
    text = str(env.write("some.txt", ""))
    result = call("run_macro", name="Test/Files")
    assert result["dialog"] == {"type": "open a file", "message": "Which one?", "file_types": "Text (*.txt)|*.txt"}, result
    result = call("run_macro", name="Test/Files", dialogs=[{"paths": [text]}, {"paths": ["a", "b"]}, {"paths": ["c"]}])
    assert result["log"] == text + "|a+b|c", result
    assert "no file named" in call("run_macro", name="Test/Files", dialogs=[{"paths": [text + "x"]}])["error"]
    assert "single file" in call("run_macro", name="Test/Files", dialogs=[{"paths": [text, text]}])["error"]
    assert "no macro" in fails(call, "run_macro", name="gibberish")

    # Export filters
    exported = env.directory / "filtered.ass"
    assert call("export_subtitles", path=str(exported), filters=["Shout"])["log"] == "shouting"
    assert "PANNEAU" in exported.read_text(encoding="utf-8-sig") and "BONJOUR" in exported.read_text(encoding="utf-8-sig")
    assert "Bonjour" in call("list_lines", ids=[first])["lines"][0]["text"]
    before = exported.read_bytes()
    assert "no luck" in fails(call, "export_subtitles", path=str(exported), filters=["Broken"], overwrite=True)
    fails(call, "export_subtitles", path=str(exported), filters=["Curious"], overwrite=True)
    assert exported.read_bytes() == before and not call("get_status").get("open_dialog")

    # A real one
    line = call("add_lines", lines=[{"start_ms": 0, "end_ms": 1000, "text": "{\\k50}a{\\k50}b"}])["ids"][0]
    call("add_lines", lines=[{"start_ms": 0, "end_ms": 1000, "comment": True, "effect": "template syl", "text": "{\\pos($x,$y)}"}])
    result = call("run_macro", name="Apply karaoke template", ids=[line])
    assert result["script_changed"], result
    effects = [line for line in call("list_lines")["lines"] if line.get("effect") == "fx"]
    assert [line["text"].split("}")[-1] for line in effects][-2:] == ["a", "b"], effects


def test_batch(env):
    """Finding lines, and changing many at once"""
    video = write_video(env.directory / "video.y4m")
    _, call = env.start(env.write("batch.ass", SCRIPT), video)
    wait_until(lambda: call("get_status")["video"])
    original = call("list_lines")
    first, sign, comment, last = (line["id"] for line in original["lines"])

    # Selection
    def select(**arguments):
        return call("set_selection", **arguments)["selected_ids"]
    assert select(find="BONJOUR") == [first]
    assert select(find="bonjour", match_case=True, invert=True) == [first, sign, comment, last]
    assert select(find="bonjour", invert=True, type="dialogue") == [sign, last]
    assert select(find="Default", field="style", match="whole", action="remove") == [sign, last]
    assert select(ids=[first], action="add") == [first, sign, last]
    assert select(find="^.{0,3}Bon|PAN", match="regex", action="keep") == [first, sign]
    assert select(ids=[last, first]) == [first, last] and call("get_status")["script"]["active_line"] == last
    assert select(ids=[last, first], active_id=first) == [first, last] and call("get_status")["script"]["active_line"] == first
    assert "no line selected" in fails(call, "set_selection", find="nowhere to be found")
    assert "isn't valid" in fails(call, "set_selection", find="(", match="regex")
    assert "either ids or find" in fails(call, "set_selection", action="add")
    assert "must be one of" in fails(call, "set_selection", ids=[first], active_id=last)
    assert call("list_lines") == original

    # Find and replace
    def text(id):
        return call("list_lines", ids=[id])["lines"][0]["text"]
    result = call("find_replace", find="bonjour")
    assert result["lines_found"] == 1 and result["lines"][0]["id"] == first and "replaced" not in result, result
    assert result["revision"] == original["revision"], result
    result = call("find_replace", find="bonjour", replace_with="Salut\nà tous")
    assert result["replaced"] == 1 and text(first) == "Salut\\Nà tous, ça va ?" and result["lines"][0]["text"] == text(first), result
    call("undo")
    assert call("list_lines") == original

    call("update_lines", changes=[{"ids": [first], "text": "{\\b1}b{\\i1}on b1on{\\b0}"}])
    assert call("find_replace", find="b(1|on)", match="regex", replace_with="<$1>", skip_tags=True)["replaced"] == 2
    # The tags within a match go away with it
    assert text(first) == "{\\b1}<on> <1>on{\\b0}", text(first)
    call("undo")
    assert call("find_replace", find="(?<=1)on$", match="regex", replace_with="\\\\N$&", skip_tags=True)["replaced"] == 1
    assert text(first) == "{\\b1}b{\\i1}on b1\\Non{\\b0}", text(first)
    call("undo")
    assert call("find_replace", find="b", replace_with="B", skip_tags=True)["replaced"] == 2
    assert text(first) == "{\\b1}B{\\i1}on B1on{\\b0}", text(first)
    call("undo")
    assert call("find_replace", find="b1", match="regex", replace_with="x")["replaced"] == 2 and text(first).startswith("{\\x}")
    call("undo", count=2)

    assert "Give some text" in fails(call, "find_replace", find="")
    assert call("find_replace", find="alice", field="actor", match="whole", replace_with="Bob, le\nchef")["lines"][0]["actor"] == "Bob; le chef"
    call("undo")
    assert call("find_replace", find="Default", field="style", replace_with="Sign", ids=[first])["replaced"] == 1
    assert [line["style"] for line in call("list_lines")["lines"]] == ["Sign", "Sign", "Default", "Missing"]
    call("undo")
    assert call("find_replace", find="nowhere to be found", replace_with="")["replaced"] == 0
    assert "script has changed" in fails(call, "find_replace", find="a", replace_with="b", expected_revision=original["revision"] + 1000)
    assert call("list_lines") == original

    # Shifting
    def times():
        return [(line["start_ms"], line["end_ms"]) for line in call("list_lines")["lines"]]
    before = times()
    result = call("shift_times", ms=1500)
    assert result["lines"] == 4 and times() == [(start + 1500, end + 1500) for start, end in before], result
    call("undo")
    result = call("shift_times", ms=-1500, times="start", from_id=sign)
    assert result["lines"] == 3 and times() == [before[0], *((max(start - 1500, 0), end) for start, end in before[1:])], times()
    assert result.get("stopped_at_zero", 0) == sum(start < 1500 for start, end in before[1:]), result
    call("undo")
    frames = [(line["first_frame"], line["last_frame"]) for line in call("list_lines", ids=[first, last], frames=True)["lines"]]
    call("shift_times", frames=2, ids=[last, first])
    assert [(line["first_frame"], line["last_frame"]) for line in call("list_lines", ids=[first, last], frames=True)["lines"]] == [(a + 2, b + 2) for a, b in frames]
    call("undo")
    assert call("shift_times", ms=-900000, times="end")["end_before_start"] > 0
    call("undo")
    for arguments in ({}, {"ms": 1, "frames": 1}, {"ms": 0}, {"ms": 1, "ids": [first], "from_id": first}):
        fails(call, "shift_times", **arguments)
    assert call("list_lines") == original

    # Post-processing
    call("update_lines", changes=[{"ids": [first], "start_ms": 100, "end_ms": 900}, {"ids": [last], "start_ms": 1000, "end_ms": 1500}])
    result = call("postprocess_timing", lead_in_ms=50, lead_out_ms=20, ids=[first, last, comment])
    assert result["changed_ids"] == [first, last] and (times()[0], times()[3]) == ((50, 920), (950, 1520)), times()
    call("undo")
    call("update_lines", changes=[{"ids": [last], "style": "Default"}])
    call("postprocess_timing", max_gap_ms=100, bias=0.5, styles=["Default"])
    assert (times()[0], times()[3]) == ((100, 950), (950, 1500)), times()
    call("undo", count=2)
    env.write("keys.txt", "# keyframe format v1\nfps 0\n0\n26\n40\n")
    call("open_file", path=str(env.directory / "keys.txt"), type="keyframes")
    call("postprocess_timing", start_before_keyframe_ms=100, end_after_keyframe_ms=0, ids=[last])
    assert call("list_lines", ids=[last], frames=True)["lines"][0]["first_frame"] == 26, call("list_lines", ids=[last], frames=True)
    call("undo")
    result = call("postprocess_timing", max_gap_ms=1, ids=[last])
    assert result["changed"] == 0 and result["lines"] == 1, result
    assert "at least one thing" in fails(call, "postprocess_timing", bias=1)
    assert "no style named" in fails(call, "postprocess_timing", lead_in_ms=1, styles=["Nope"])
    assert "isn't a comment" in fails(call, "postprocess_timing", lead_in_ms=1, ids=[comment])
    call("close_file", type="video")
    call("close_file", type="keyframes")
    assert "no keyframes" in fails(call, "postprocess_timing", start_before_keyframe_ms=100)


def test_conversions(env):
    """Changing the resolution and the frame rate"""
    video = write_video(env.directory / "video.y4m")
    _, call = env.start(env.write("resolution.ass", SCRIPT), video)
    wait_until(lambda: call("get_status")["video"])
    original = call("list_lines")
    sign = original["lines"][1]["id"]

    result = call("resample_resolution", convert_colors=False)
    assert (result["from"], result["to"]) == ("640x360", "320x180") and "colors_to" not in result, result
    line = call("list_lines", ids=[sign])["lines"][0]
    assert line["text"].startswith("{\\pos(160,90)}"), line
    assert [style["size"] for style in call("list_styles")["styles"]] == [10, 15]
    assert "already has this resolution" in fails(call, "resample_resolution", convert_colors=False)
    call("undo")
    assert call("list_lines") == original

    assert "aspect_ratio" in fails(call, "resample_resolution", width=640, height=480)
    for arguments, position in (({"aspect_ratio": "stretch"}, "320,240"), ({"aspect_ratio": "add_borders"}, "320,240"),
                                ({"margin_bottom": 120}, "320,180")):
        call("resample_resolution", width=640, height=480, convert_colors=False, **arguments)
        assert call("list_lines", ids=[sign])["lines"][0]["text"].startswith("{\\pos(%s)}" % position), arguments
        call("undo")
    assert "leave nothing" in fails(call, "resample_resolution", width=640, height=480, margin_left=-1000)
    assert "not both" in fails(call, "resample_resolution", width=640, height=480, margin_left=1, aspect_ratio="stretch")

    result = call("resample_resolution", width=640, height=360, source_matrix="TV.601", matrix="TV.709")
    assert (result["colors_from"], result["colors_to"]) == ("TV.601", "TV.709"), result
    assert call("get_script_info")["info"]["YCbCr Matrix"] == "TV.709"
    assert call("list_styles")["styles"][1]["primary_color"] not in ("&H0000FFFF", ""), call("list_styles")
    call("undo")
    assert "both" in fails(call, "resample_resolution", matrix="TV.709")

    call("update_lines", changes=[{"ids": [sign], "text": "{\\t(0,1000,\\frz20)}x", "start_ms": 1000, "end_ms": 3000}])
    call("transform_framerate", from_fps="video", to_fps="50")
    line = call("list_lines", ids=[sign])["lines"][0]
    assert (line["start_ms"], line["end_ms"], line["text"]) == (500, 1500, "{\\t(0,500,\\frz20)}x"), line
    call("undo")
    assert "from_fps must be" in fails(call, "transform_framerate", from_fps="x", to_fps="25")
    assert call("list_lines", ids=[sign])["lines"][0]["start_ms"] == 1000


def test_text(env):
    """Spelling and karaoke"""
    for language, words in (("fr_FR", ["bonjour", "va", "fin", "vérifier", "à", "ça"]), ("en_US", ["hello"])):
        folder = env.directory / "user/dictionaries"
        folder.mkdir(exist_ok=True)
        (folder / f"{language}.aff").write_text("SET UTF-8\nTRY esianrtolcdugmphbyfvkwz\n")
        (folder / f"{language}.dic").write_text(f"{len(words)}\n" + "\n".join(words) + "\n")
    _, call = env.start(env.write("text.ass", SCRIPT))
    first, sign, comment, last = (line["id"] for line in call("list_lines")["lines"])

    call("update_lines", changes=[{"ids": [first, last], "text": "{\\i1}Bonjuor{\\i0} fin"}])
    language = call("get_options", search="Spell Checker/Language")["options"]
    result = call("check_spelling", language="fr_FR")
    words = {word["word"]: word for word in result["words"]}
    assert words["Bonjuor"]["ids"] == [first, last] and words["Bonjuor"]["count"] == 2 and words["Bonjuor"]["suggestions"][0].lower() == "bonjour", result
    assert not {"fin", "i1", "à", "vérifier"} & words.keys(), result
    assert "à" in {word["word"] for word in call("check_spelling", language="en_US", comments=True)["words"]}
    assert call("check_spelling", language="fr_FR", ids=[last], add_words=["Bonjuor"])["unknown_words"] == 0
    assert call("check_spelling", language="fr_FR", ids=[last], remove_words=["Bonjuor"])["unknown_words"] == 1
    error = fails(call, "check_spelling", language="xx_XX")
    assert "en_US" in error and "fr_FR" in error, error
    # This doesn't change what the user chose
    assert call("get_options", search="Spell Checker/Language")["options"] == language

    lines = [("Romaji", "{\\k20}ka{\\k30}ra{\\k10}o{\\k40}ke"), ("Romaji", "{\\k20}so{\\k30}ra"), ("Romaji", "{\\k10}x{\\k20}y{\\k30}z"),
             ("Kanji", "からおけ"), ("Kanji", "{\\an8}空"), ("Kanji", "一二三四五六")]
    ids = call("add_lines", lines=[{"start_ms": 0, "end_ms": 1000, "style": style, "text": text} for style, text in lines])["ids"]
    result = call("match_karaoke", source_style="Romaji", target_style="Kanji")
    assert [line["target_id"] for line in result["changed"]] == ids[3:5] and result["not_changed"][0]["target_id"] == ids[5], result
    assert result["changed"][0]["groups"][0] == {"syllables": ["ka"], "characters": "か"}, result
    texts = [line["text"] for line in call("list_lines", ids=ids[3:])["lines"]]
    assert texts == ["{\\k20}か{\\k30}ら{\\k10}お{\\k40}け", "{\\k50}空", "一二三四五六"], texts
    groups = [{"syllables": 1, "characters": 2}, {"syllables": 0, "characters": 1}, {"syllables": 2, "characters": 3}]
    call("match_karaoke", pairs=[{"source_id": ids[2], "target_id": ids[5], "groups": groups}])
    assert call("list_lines", ids=[ids[5]])["lines"][0]["text"] == "{\\k10}一二{\\k0}三{\\k50}四五六"
    for groups, error in (([{"syllables": 4, "characters": 1}], "more syllables"), ([{"syllables": 1, "characters": 7}], "more characters"),
                          ([{"syllables": 3, "characters": 1}], "characters are left"), ([{"syllables": 1, "characters": 6}], "syllables are left")):
        result = call("match_karaoke", pairs=[{"source_id": ids[2], "target_id": ids[5], "groups": groups}])
        assert error in result["not_changed"][0]["error"] and not result["changed"], (groups, result)
    assert "can't be paired" in fails(call, "match_karaoke", source_style="Romaji", target_style="Default")


def test_options(env):
    _, call = env.start()
    result = call("get_options", search="timing post")
    assert result["options"]["Tool/Timing Post Processor/Lead/IN"] == 100 and len(result["options"]) > 10, result
    assert len(call("get_options")["options"]) > 300
    result = call("set_option", name="Tool/Timing Post Processor/Lead/IN", value="120")
    assert (result["previous_value"], result["value"]) == (100, 120), result
    assert call("set_option", name="Tool/Timing Post Processor/Lead/IN")["value"] == 100
    assert "an integer" in fails(call, "set_option", name="Tool/Timing Post Processor/Lead/IN", value="x")
    color = "Colour/Subtitle Grid/Background/Comment"
    assert call("set_option", name=color, value="#102030")["value"].startswith("#102030")
    assert "a color" in fails(call, "set_option", name=color, value="blue-ish")
    assert call("set_option", name="Tool/Paste Lines Over/Fields", value=json.dumps([True] * 11))["value"] == [True] * 11
    assert "JSON array" in fails(call, "set_option", name="Tool/Paste Lines Over/Fields", value="[1]")
    assert "true or false" in fails(call, "set_option", name="App/Auto/Save", value="1")
    assert "no option" in fails(call, "set_option", name="Nope", value="1")
    for name in ("MCP/Enabled", "Path/Automation/Autoload", "App/Auto/Check For Updates"):
        assert "Only the user" in fails(call, "set_option", name=name, value="false")
    assert call("get_options", search="MCP/")["only_the_user_can_change"] == ["MCP/Enabled"]


def test_files(env):
    path = env.write("files.ass", SCRIPT)
    other = env.write("other.ass", SCRIPT.replace("PANNEAU", "AUTRE"))
    _, call = env.start(path)

    assert "never been saved" not in call.text("save_subtitles")
    call("update_lines", changes=[{"ids": [call("list_lines")["lines"][0]["id"]], "text": "Changé"}])
    assert "unsaved changes" in fails(call, "open_file", path=str(other))
    assert "unsaved changes" in fails(call, "close_file", type="subtitles")
    assert call("get_status")["script"]["path"] == str(path)
    call("save_subtitles")
    assert "Changé" in path.read_text(encoding="utf-8-sig") and not call("get_status")["script"]["unsaved_changes"]

    # Files are only replaced on demand
    before = other.read_bytes()
    assert "already exists" in fails(call, "save_subtitles", path=str(other))
    assert "already exists" in fails(call, "export_subtitles", path=str(other))
    assert other.read_bytes() == before
    copy = env.directory / "é copie.ass"
    assert call("save_subtitles", path=str(copy))["path"] == str(copy) and copy.exists()
    assert call("get_status")["script"]["path"] == str(copy)
    assert "only be saved as .ass" in fails(call, "save_subtitles", path=str(env.directory / "x.srt"))
    assert "must be absolute" in fails(call, "save_subtitles", path="x.ass")
    assert fails(call, "save_subtitles", path=str(env.directory / "nowhere" / "x.ass"))
    assert call("get_status")["script"]["path"] == str(copy)

    srt = env.directory / "out.srt"
    call("export_subtitles", path=str(srt))
    assert "Changé" in srt.read_text(encoding="utf-8-sig") and call("get_status")["script"]["path"] == str(copy)
    call("export_subtitles", path=str(srt), overwrite=True, filters=["Fix Styles"])
    assert "Fix Styles" in fails(call, "export_subtitles", path=str(srt), overwrite=True, filters=["Nope"])
    assert "Nothing was written" in fails(call, "export_subtitles", path=str(env.directory / "out.sub"))

    status = call("open_file", path=str(other))
    assert status["script"]["path"] == str(other) and call("list_lines", text="AUTRE")["matches"] == 1, status
    call("add_lines", lines=[{"start_ms": 0, "end_ms": 1, "text": "perdu"}])
    assert call("open_file", path=str(srt), discard_changes=True)["script"]["path"] == str(srt)
    assert "no such file" in fails(call, "open_file", path=str(env.directory / "missing.ass"))
    assert "Error loading file" in fails(call, "open_file", path=str(env.write("bad.mkv", "not a video")))
    assert "run code" in fails(call, "open_file", path=str(env.write("script.avs", "Version()")))
    assert "use the type argument" in fails(call, "open_file", path=str(env.write("what.bin", "")))
    assert call("get_status")["video"] is None

    assert "No video" in fails(call, "save_file", type="timecodes", path=str(env.directory / "times.txt"))
    video = write_video(env.directory / "opened.y4m")
    assert call("open_file", path=str(video), type="video")["video"]["frames"] == 60
    call("save_file", type="timecodes", path=str(env.directory / "times.txt"))
    assert (env.directory / "times.txt").read_text().splitlines()[:3] == ["# timecode format v2", "0", "40"]
    env.write("keys.txt", "# keyframe format v1\nfps 0\n0\n20\n40\n")
    assert call("open_file", path=str(env.directory / "keys.txt"), type="keyframes")["video"]["keyframes"] == 3
    assert "already exists" in fails(call, "save_file", type="keyframes", path=str(env.directory / "keys.txt"))
    assert call("save_file", type="keyframes", path=str(env.directory / "keys2.txt"))["keyframes"] == 3
    assert (env.directory / "keys2.txt").read_text().split()[-3:] == ["0", "20", "40"]
    assert "end in .txt" in fails(call, "save_file", type="keyframes", path=str(env.directory / "keys.lua"))
    assert call("open_file", path=str(write_audio(env.directory / "opened.wav")))["audio"]["duration_ms"] == 6000
    call("save_file", type="audio_clip", path=str(env.directory / "clip.wav"), from_ms=1000, to_ms=2500)
    with wave.open(str(env.directory / "clip.wav")) as clip:
        assert clip.getnframes() / clip.getframerate() == 1.5
    first = call("list_lines", limit=1)["lines"][0]
    result = call("save_file", type="audio_clip", path=str(env.directory / "clip.wav"), ids=[first["id"]], overwrite=True)
    assert (result["from_ms"], result["to_ms"]) == (first["start_ms"], first["end_ms"]), result
    assert "no audio" in fails(call, "save_file", type="audio_clip", path=str(env.directory / "clip2.wav"), from_ms=7000, to_ms=8000)
    assert call("close_file", type="audio")["audio"] is None and call("close_file", type="video")["video"] is None
    dummy = call("open_dummy_video", fps="25", duration_ms=2000, color="#FF0000")["video"]
    assert dummy["frames"] == 50 and dummy["resolution"] == {"width": 320, "height": 180}, dummy
    wait_until(lambda: not call("get_status").get("open_dialog"))
    assert call("pick_colors", frame=40, show="video", points=[{"x": 100, "y": 100}])["colors"][0]["color"] == "&H0000FF&"
    assert "fraction" in fails(call, "open_dummy_video", fps="x")
    assert call("close_file", type="video")["video"] is None
    # The video's properties were added to the script
    status = call("close_file", type="subtitles", discard_changes=True)
    assert "path" not in status["script"] and status["script"]["lines"] == 1, status
    assert "never been saved" in fails(call, "save_subtitles")

    # Which of the tracks to open can only be chosen by its number
    tracks = str(write_tracks(env.directory / "tracks.mkv"))
    error = fails(call, "open_file", path=tracks, type="audio")
    assert "several tracks" in error and "Track 00" in error and "Track 01" in error and "Track 02" not in error, error
    assert "no track 2 " in fails(call, "open_file", path=tracks, type="audio", track=2)
    assert call("get_status")["audio"] is None
    assert [call("open_file", path=tracks, type="audio", track=i)["audio"]["channels"] for i in (1, 0)] == [2, 1]
    error = fails(call, "open_file", path=tracks, type="subtitles", discard_changes=True)
    assert "several tracks" in error and "Dialogue" in error and "Signs" in error, error
    for track, text in ((3, "PANNEAU"), (2, "Bonjour")):
        call("open_file", path=tracks, type="subtitles", track=track, discard_changes=True)
        assert [line["text"] for line in call("list_lines")["lines"]] == [text]


def test_assets(env):
    """Fonts, attachments and catalogs of styles"""
    _, call = env.start(env.write("assets.ass", SCRIPT))
    original = call("list_styles")

    # Fonts. Which ones exist depends on the machine.
    result = call("collect_fonts")
    assert "copied" not in result and (result["fonts"] or result["problems"]), result
    folder = env.directory / "polices é"
    result = call("collect_fonts", folder=str(folder))
    assert sorted(file.name for file in folder.iterdir()) == sorted(os.path.basename(font) for font in result["fonts"]), result
    if result["fonts"]:
        assert result["copied"], result
        archive = env.directory / "fonts.zip"
        call("collect_fonts", zip=str(archive))
        assert len(zipfile.ZipFile(archive).namelist()) == len(result["fonts"])
        assert "already exists" in fails(call, "collect_fonts", zip=str(archive))
        call("collect_fonts", zip=str(archive), overwrite=True)
    assert "end in .zip" in fails(call, "collect_fonts", zip=str(env.directory / "fonts"))
    assert "is a file" in fails(call, "collect_fonts", folder=str(env.directory / "assets.ass"))
    assert "must be absolute" in fails(call, "collect_fonts", folder="fonts")

    # Attachments
    data = bytes(range(256)) * 5
    paths = []
    for name in ("Une police.ttf", "image.png"):
        (env.directory / name).write_bytes(data)
        paths.append(str(env.directory / name))
    assert call("manage_attachments", action="add", paths=paths)["attachments"] == ["Une police.ttf", "image.png"]
    attachments = call("get_script_info")["attachments"]
    assert [(file["name"], file["type"]) for file in attachments] == [("Une police.ttf", "font"), ("image.png", "graphic")], attachments
    copy = env.directory / "copie.ttf"
    call("manage_attachments", action="extract", names=["Une police.ttf"], path=str(copy))
    assert copy.read_bytes() == data
    assert "already exists" in fails(call, "manage_attachments", action="extract", names=["Une police.ttf"], path=str(copy))
    assert "same extension" in fails(call, "manage_attachments", action="extract", names=["Une police.ttf"], path=str(env.directory / "x.lua"))
    assert "no attachment" in fails(call, "manage_attachments", action="delete", names=["image.png", "nope.png"])
    assert "neither" in fails(call, "manage_attachments", action="add", paths=[paths[0], str(env.write("secret.txt", "x"))])
    assert "no file" in fails(call, "manage_attachments", action="add", paths=[str(env.directory / "nope.ttf")])
    assert call("manage_attachments", action="delete", names=["image.png"])["attachments"] == ["Une police.ttf"]
    call("undo", count=2)
    assert call("get_script_info")["attachments"] == []

    # Catalogs
    result = call("manage_style_catalog", action="copy_to_catalog", catalog="Séries", names=["Sign"])
    assert result["copied"] == ["Sign"] and result["styles"][0]["size"] == 30, result
    assert {"name": "Séries", "styles": ["Sign"]} in call("manage_style_catalog", action="list")["catalogs"]
    call("set_style", name="Sign", size=50)
    assert "already a style" in fails(call, "manage_style_catalog", action="copy_to_catalog", catalog="Séries")
    assert call("manage_style_catalog", action="list", catalog="Séries")["styles"][0]["size"] == 30
    assert "already a style" in fails(call, "manage_style_catalog", action="copy_to_script", catalog="Séries")
    assert call("manage_style_catalog", action="copy_to_script", catalog="Séries", overwrite=True)["copied"] == ["Sign"]
    assert call("list_styles")["styles"] == original["styles"]
    call("manage_style_catalog", action="copy_to_catalog", catalog="Séries", overwrite=True)
    assert [style["name"] for style in call("manage_style_catalog", action="delete_styles", catalog="Séries", names=["sign"])["styles"]] == ["Default"]
    for arguments, error in (({"action": "copy_to_script", "catalog": "Séries", "names": ["Sign"]}, "no style named"),
                             ({"action": "copy_to_script", "catalog": "Nope"}, "Séries"),
                             ({"action": "copy_to_catalog", "catalog": "../x"}, "can't be the name"),
                             ({"action": "delete_catalog"}, "name of a catalog")):
        assert error in fails(call, "manage_style_catalog", **arguments), arguments
    call("manage_style_catalog", action="delete_catalog", catalog="Séries")
    assert not any(catalog["name"] == "Séries" for catalog in call("manage_style_catalog", action="list")["catalogs"])
    other = str(env.write("other.ass", SCRIPT.replace("Style: Sign", "Style: Panneau")))
    assert call("manage_style_catalog", action="copy_to_script", from_file=other, names=["Panneau"])["copied"] == ["Panneau"]
    assert [style["name"] for style in call("list_styles")["styles"]] == ["Default", "Sign", "Panneau"]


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
        terminate(int(call("list_windows")[0]["id"]))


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


def run(name, function, aegisub, bridge):
    with tempfile.TemporaryDirectory() as directory:
        env = Environment(aegisub, bridge, directory)
        start = time.time()
        try:
            function(env)
            print(f"ok      {name} ({time.time() - start:.1f} s)", flush=True)
            return True
        except Exception as error:
            # The first frame is this function, and the second one the test
            where = error.__traceback__.tb_next or error.__traceback__
            print(f"FAILED  {name}, line {where.tb_lineno}: {type(error).__name__}: {str(error)[:2000]}", flush=True)
            return False
        finally:
            env.close()


def main():
    tests = {name[5:]: function for name, function in globals().items() if name.startswith("test_")}
    aegisub, bridge, *selected = sys.argv[1:]
    # Each test has its own profile and display, so they can run at the same time
    with concurrent.futures.ThreadPoolExecutor(4) as executor:
        results = [executor.submit(run, name, tests[name], aegisub, bridge) for name in selected or tests]
        return not all(result.result() for result in results)


if __name__ == "__main__":
    sys.exit(main())
