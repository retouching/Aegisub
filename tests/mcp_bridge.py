"""Check that aegisub-mcp speaks MCP over its standard input and output."""

import json
import os
import subprocess
import sys
import tempfile


def main():
    with tempfile.TemporaryDirectory() as directory:
        env = os.environ | {"AEGISUB_MCP_DIR": directory}
        bridge = subprocess.Popen(sys.argv[1], env=env, stdin=subprocess.PIPE, stdout=subprocess.PIPE)

        def ask(method, params=None, id=1):
            message = {"jsonrpc": "2.0", "id": id, "method": method}
            if params is not None:
                message["params"] = params
            bridge.stdin.write(json.dumps(message).encode() + b"\n")
            bridge.stdin.flush()
            line = bridge.stdout.readline()
            assert line.endswith(b"\n") and not line.endswith(b"\r\n"), line
            answer = json.loads(line)
            assert answer["jsonrpc"] == "2.0" and answer["id"] == id, answer
            return answer["result"]

        result = ask("initialize", {
            "protocolVersion": "2025-06-18",
            "capabilities": {},
            "clientInfo": {"name": "test", "version": "1"},
        })
        assert result["protocolVersion"] == "2025-06-18", result
        assert result["serverInfo"]["version"], result
        bridge.stdin.write(b'{"jsonrpc":"2.0","method":"notifications/initialized"}\r\n')

        tools = ask("tools/list", id="tools \u3042")["tools"]
        assert "get_status" in [tool["name"] for tool in tools], tools

        result = ask("tools/call", {"name": "get_status", "arguments": {}})
        assert result["isError"] and "No running Aegisub" in result["content"][0]["text"], result

        bridge.stdin.close()
        assert bridge.wait(10) == 0
        assert bridge.stdout.read() == b""


if __name__ == "__main__":
    main()
