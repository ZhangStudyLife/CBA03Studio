"""python-can transport using the adapter shipped with this Studio edition."""
import json
from pathlib import Path
from queue import Empty, Queue
import subprocess
import threading
import time

import can

INSTALL = Path(__file__).resolve().parents[2]


class StudioBus(can.BusABC):
    def __init__(self, channel="0", bitrate=1000000, fd=False, data_bitrate=5000000, **options):
        if str(channel) != "0":
            raise can.CanInitializationError("Studio uses channel 0 of the single-channel adapter")
        super().__init__(channel=channel, **options)
        self.channel_info = "CBA03 Studio / CAN0"
        self._can_protocol = can.CanProtocol.CAN_FD if fd else can.CanProtocol.CAN_20
        self._rx = Queue(maxsize=32768)
        self._responses = Queue()
        self._tx_lock = threading.Lock()
        self._failure = None
        self._child = subprocess.Popen(
            [str(INSTALL / "CBA03Link.exe"), "--can-stream", str(bitrate), str(data_bitrate if fd else 0)],
            stdin=subprocess.PIPE, stdout=subprocess.PIPE, encoding="utf-8",
            creationflags=subprocess.CREATE_NO_WINDOW)
        self._reader = threading.Thread(target=self._read, daemon=True)
        self._reader.start()
        try:
            self._response("ready", 10)
        except BaseException:
            self.shutdown()
            raise

    def _response(self, expected, timeout):
        try:
            event = self._responses.get(timeout=timeout)
        except Empty:
            raise can.CanOperationError("Timed out waiting for adapter " + expected) from None
        if event != expected:
            raise can.CanOperationError(self._failure or "Adapter closed")

    def _read(self):
        try:
            for line in self._child.stdout:
                msg = json.loads(line)
                if msg["event"] == "rx":
                    frame = can.Message(timestamp=time.time(), arbitration_id=msg["id"],
                                        is_extended_id=msg["ext"], is_fd=msg["fd"],
                                        bitrate_switch=msg["fd"], data=bytes.fromhex(msg["hex"]))
                    self._rx.put_nowait(frame)
                elif msg["event"] == "error":
                    raise can.CanOperationError(msg["text"])
                else:
                    self._responses.put(msg["event"])
            self._failure = "Adapter closed"
        except Exception as exc:
            self._failure = str(exc) or type(exc).__name__
        finally:
            self._responses.put("closed")
            if not self._rx.full():
                self._rx.put_nowait(None)

    def send(self, msg, timeout=None):
        if msg.is_remote_frame or msg.is_error_frame:
            raise can.CanOperationError("Studio accepts CAN data frames only")
        with self._tx_lock:
            if self._failure:
                raise can.CanOperationError(self._failure)
            packet = dict(id=msg.arbitration_id, ext=msg.is_extended_id, fd=msg.is_fd, hex=msg.data.hex())
            self._child.stdin.write(json.dumps(packet) + "\n")
            self._child.stdin.flush()
            try:
                self._response("sent", timeout)
            except can.CanOperationError as exc:
                self._failure = str(exc)
                raise

    def _recv_internal(self, timeout):
        if self._failure:
            raise can.CanOperationError(self._failure)
        try:
            frame = self._rx.get(timeout=timeout)
        except Empty:
            return None, False
        if frame is None:
            raise can.CanOperationError(self._failure)
        return frame, False

    def shutdown(self):
        if self._is_shutdown:
            return
        super().shutdown()
        if hasattr(self, "_child"):
            try:
                self._child.stdin.close()
            except OSError:
                pass
            try:
                self._child.wait(timeout=3)
            except subprocess.TimeoutExpired:
                self._child.kill()
                self._child.wait()
            self._reader.join()
            self._child.stdout.close()
