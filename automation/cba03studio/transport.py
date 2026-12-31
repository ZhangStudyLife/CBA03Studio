"""python-can transport using the adapter shipped with this Studio edition."""
from collections import deque
import json
from pathlib import Path
from queue import Empty, Queue
import subprocess
import threading
import time

import can

INSTALL = Path(__file__).resolve().parents[2]
# A full 64 KiB descriptor fits in 10,923 Classic CAN fragments.
RX_QUEUE_LIMIT = 16384


class StudioBus(can.BusABC):
    def __init__(self, channel="0", bitrate=1000000, fd=False, data_bitrate=5000000, **options):
        if str(channel) != "0":
            raise can.CanInitializationError("Studio uses channel 0 of the single-channel adapter")
        super().__init__(channel=channel, **options)
        self.channel_info = "CBA03 Studio / CAN0"
        self._can_protocol = can.CanProtocol.CAN_FD if fd else can.CanProtocol.CAN_20
        self._rx = deque()
        self._rx_ready = threading.Condition()
        self._overrun = False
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

    def _fail(self, reason):
        with self._rx_ready:
            self._failure = self._failure or reason
            self._rx.clear()
            self._rx_ready.notify_all()

    def _read(self):
        try:
            for line in self._child.stdout:
                msg = json.loads(line)
                if msg["event"] == "rx":
                    with self._rx_ready:
                        if self._overrun:
                            continue
                        if len(self._rx) >= RX_QUEUE_LIMIT:
                            # Never let a partial transaction look successful, or lose the TX reader.
                            self._rx.clear()
                            self._overrun = True
                        else:
                            self._rx.append((time.time(), msg["id"], msg["ext"], msg["fd"], bytes.fromhex(msg["hex"])))
                        self._rx_ready.notify()
                elif msg["event"] == "error":
                    raise can.CanOperationError(msg["text"])
                elif msg["event"] in ("ready", "sent"):
                    self._responses.put(msg["event"])
                else:
                    raise can.CanOperationError("Unknown adapter event")
            self._fail("Adapter closed")
        except Exception as exc:
            self._fail(str(exc) or type(exc).__name__)
        finally:
            self._responses.put("closed")

    def send(self, msg, timeout=None):
        if msg.is_remote_frame or msg.is_error_frame:
            raise can.CanOperationError("Studio accepts CAN data frames only")
        with self._tx_lock:
            if self._failure or self._is_shutdown:
                raise can.CanOperationError(self._failure or "Adapter closed")
            packet = dict(id=msg.arbitration_id, ext=msg.is_extended_id, fd=msg.is_fd, hex=msg.data.hex())
            try:
                self._child.stdin.write(json.dumps(packet, separators=(",", ":")) + "\n")
                self._child.stdin.flush()
                self._response("sent", timeout)
            except (OSError, ValueError, can.CanOperationError) as exc:
                self._fail(str(exc) or "Adapter closed")
                raise can.CanOperationError(self._failure) from exc

    def _recv_internal(self, timeout):
        with self._rx_ready:
            if not self._rx_ready.wait_for(lambda: self._failure or self._overrun or self._rx, timeout):
                return None, False
            if self._failure:
                raise can.CanOperationError(self._failure)
            if self._overrun:
                self._overrun = False
                raise can.CanOperationError("CAN receive queue overflow; pending frames discarded")
            timestamp, can_id, extended, fd, data = self._rx.popleft()
        return can.Message(timestamp=timestamp, arbitration_id=can_id, is_extended_id=extended,
                           is_fd=fd, bitrate_switch=fd, data=data), False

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
