"""Local IPC v1. Each connection executes one request at a time."""
import ctypes
import json
import os
from pathlib import Path
import re
import struct
import subprocess
import threading
from dataclasses import dataclass
from google.protobuf.message import DecodeError
from . import easydrc_ipc_pb2 as pb


class EasyDrcError(Exception):
    def __init__(self, code: str, message: str):
        super().__init__(f"{code}: {message}")
        self.code = code
        self.message = message


@dataclass(frozen=True)
class Instance:
    id: str
    pid: int


def _registry() -> Path:
    if directory := os.environ.get("EASYDRC_IPC_DIR"):
        return Path(directory)
    return Path(os.environ["LOCALAPPDATA"]) / "EasyDRC" / "ipc"


def _pipe(instance_id: str) -> str:
    if not re.fullmatch(r"[0-9a-f]{32}", instance_id):
        raise ValueError("Invalid instance id")
    return r"\\.\pipe\easydrc-" + instance_id


def instances() -> list[Instance]:
    """List live local endpoints. Stale records after a crash are ignored."""
    if os.name != "nt":
        return []
    result = []
    for entry in _registry().glob("*.json"):
        try:
            if ctypes.windll.kernel32.WaitNamedPipeW(_pipe(entry.stem), 1):
                data = json.loads(entry.read_bytes())
                result.append(Instance(entry.stem, int(data["pid"])))
        except (OSError, KeyError, ValueError, TypeError):
            continue
    return sorted(result, key=lambda i: i.pid)


def _read(stream, size: int) -> bytes:
    first = stream.read(size)
    if not first:
        raise EOFError("EasyDRC closed the connection")
    if len(first) == size:
        return first
    data = bytearray(first)
    while len(data) < size:
        block = stream.read(size - len(data))
        if not block:
            raise EOFError("EasyDRC closed the connection")
        data.extend(block)
    return bytes(data)


class Connection:
    def __init__(self, reader, writer, *, child=None, token=""):
        self.reader = reader
        self.writer = writer
        self.child = child
        self.request_limit = 4 * 1024 * 1024 if child else 65536
        self.lock = threading.Lock()
        try:
            welcome = self.call("welcome", hello=pb.Hello(major=1, token=token))
            if welcome.major != 1 or welcome.dbu_nm != 2 or welcome.desktop != (child is None):
                raise EasyDrcError("VERSION_MISMATCH", "Expected IPC v1 with 2 nm grid")
        except BaseException:
            self.close()
            raise

    @classmethod
    def desktop(cls, instance_id: str):
        pipe = _pipe(instance_id)
        try:
            info = json.loads((_registry() / (instance_id + ".json")).read_bytes())
            token = info["token"]
            stream = open(pipe, "r+b", buffering=0)
        except (OSError, ValueError, KeyError) as exc:
            raise EasyDrcError("INSTANCE_GONE", "Cannot open desktop IPC endpoint") from exc
        return cls(stream, stream, token=token)

    @classmethod
    def offline(cls, executable):
        path = executable or os.environ.get("EASYDRC_CLI")
        if not path or not Path(path).is_file():
            raise EasyDrcError("CLI_NOT_FOUND", "Pass executable=... or set EASYDRC_CLI")
        child = subprocess.Popen([str(Path(path).resolve()), "serve", "--stdio"],
                                 stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                 creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))
        return cls(child.stdout, child.stdin, child=child)

    def call(self, expected: str, **action):
        data = pb.Request(**action).SerializeToString()
        if len(data) > self.request_limit:
            raise EasyDrcError("LIMIT_EXCEEDED", f"Request exceeds {self.request_limit} bytes")
        with self.lock:
            if self.writer.closed:
                raise EasyDrcError("CONNECTION_LOST", "Connection already closed")
            try:
                frame = struct.pack("<I", len(data)) + data
                if self.writer.write(frame) != len(frame):
                    raise OSError("Short IPC write")
                self.writer.flush()
                size, = struct.unpack("<I", _read(self.reader, 4))
                if not 0 < size <= 64 * 1024 * 1024:
                    raise OSError("Invalid IPC frame size")
                reply = pb.Response.FromString(_read(self.reader, size))
            except (OSError, EOFError, DecodeError) as exc:
                self.close()
                raise EasyDrcError("CONNECTION_LOST", str(exc)) from exc
            if reply.HasField("error"):
                raise EasyDrcError(reply.error.code, reply.error.message)
            if reply.WhichOneof("result") != expected:
                raise EasyDrcError("PROTOCOL_ERROR", f"Expected {expected}")
            return getattr(reply, expected)

    def close(self):
        try:
            self.writer.close()
        except OSError:
            pass
        if self.child is not None:
            self.reader.close()
            try:
                self.child.wait(timeout=5)
            except subprocess.TimeoutExpired:
                self.child.kill()
                self.child.wait()
