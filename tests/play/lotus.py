"""Talks to a headless Lotus emulator over its stdio MCP server.

Only the calls a player's console has an equivalent for are wrapped: power
on, press, touch, let time pass, look at the screens. Nothing here can write
the guest's memory, so a case can only do what a person could.
"""

from __future__ import annotations

import base64
import json
from pathlib import Path
import queue
import subprocess
import threading
import time
from typing import Any

# lotus_input takes Azahar NativeButton bits, not the DS key register's.
BUTTONS = {
    "A": 1 << 0,
    "B": 1 << 1,
    "X": 1 << 2,
    "Y": 1 << 3,
    "UP": 1 << 4,
    "DOWN": 1 << 5,
    "LEFT": 1 << 6,
    "RIGHT": 1 << 7,
    "L": 1 << 8,
    "R": 1 << 9,
    "START": 1 << 10,
    "SELECT": 1 << 11,
}


class LotusError(RuntimeError):
    """A call that Lotus refused, or that never came back.

    Attributes:
        detail: The structured error, or an empty mapping.
    """

    def __init__(self, message: str, detail: dict[str, Any] | None = None):
        super().__init__(message)
        self.detail = detail or {}


def _payload(result: dict[str, Any]) -> dict[str, Any]:
    """Returns a tool result's structured value, however it was sent."""
    structured = result.get("structuredContent")
    if isinstance(structured, dict):
        return structured
    for item in result.get("content", []):
        text = item.get("text", "")
        brace = text.find("{")
        if brace >= 0:
            try:
                value = json.loads(text[brace:])
            except ValueError:
                continue
            if isinstance(value, dict):
                return value
    return {}


class Lotus:
    """One running lotus-mcp process.

    Use it as a context manager: leaving the block stops the emulator.
    """

    def __init__(self, executable: Path, host_config: Path):
        self._process = subprocess.Popen(  # pylint: disable=consider-using-with
            [str(executable), str(host_config)],
            stdin=subprocess.PIPE,
            stdout=subprocess.PIPE,
            stderr=subprocess.DEVNULL,
        )
        self._messages: queue.Queue[dict[str, Any] | None] = queue.Queue()
        self._next_id = 0
        threading.Thread(target=self._read, daemon=True).start()
        self._request("initialize", {
            "protocolVersion": "2024-11-05",
            "capabilities": {},
            "clientInfo": {"name": "pndse-play", "version": "1"},
        })
        self._send({"jsonrpc": "2.0", "method": "notifications/initialized"})

    def __enter__(self) -> Lotus:
        return self

    def __exit__(self, *unused_error: object) -> None:
        self.close()

    def _read(self) -> None:
        for line in self._process.stdout:
            try:
                message = json.loads(line)
            except ValueError:
                continue
            self._messages.put(message)
        self._messages.put(None)

    def _send(self, message: dict[str, Any]) -> None:
        self._process.stdin.write(json.dumps(message).encode() + b"\n")
        self._process.stdin.flush()

    def _request(
        self, method: str, params: dict[str, Any], timeout: float = 60
    ) -> dict[str, Any]:
        self._next_id += 1
        request_id = self._next_id
        self._send({"jsonrpc": "2.0", "id": request_id, "method": method,
                    "params": params})
        deadline = time.monotonic() + timeout
        while True:
            try:
                message = self._messages.get(
                    timeout=max(0.0, deadline - time.monotonic()))
            except queue.Empty as error:
                raise LotusError(f"no reply in {timeout} s: {method}") from error
            if message is None:
                self._messages.put(None)
                raise LotusError(f"lotus-mcp exited during {method}")
            if message.get("id") != request_id:
                continue
            if "error" in message:
                raise LotusError(f"{method}: {message['error']}")
            return message["result"]

    def call(self, tool: str, **arguments: Any) -> dict[str, Any]:
        """Calls one tool and returns its structured value.

        Raises:
            LotusError: If the tool failed; `detail` holds what it said.
        """
        result = self._request(
            "tools/call", {"name": tool, "arguments": arguments})
        value = _payload(result)
        if result.get("isError"):
            raise LotusError(f"{tool}: {value or result}", value)
        return value

    def pictures(self, session: str) -> tuple[bytes, bytes]:
        """Returns the top and bottom screens as PNG files."""
        result = self._request("tools/call", {
            "name": "lotus_capture_image", "arguments": {"session": session}})
        images = [base64.b64decode(item["data"])
                  for item in result.get("content", [])
                  if item.get("type") == "image"]
        if len(images) != 2:
            raise LotusError(f"expected 2 pictures, got {len(images)}")
        return images[0], images[1]

    def close(self) -> None:
        """Stops the emulator, by force if it does not go by itself."""
        if self._process.poll() is None:
            self._process.stdin.close()
            try:
                self._process.wait(timeout=10)
            except subprocess.TimeoutExpired:
                self._process.kill()
                self._process.wait()
