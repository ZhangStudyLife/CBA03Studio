"""Run the RMC single-joint tracking bench and return machine-readable measurements."""
from contextlib import ExitStack
import math
import time

from rmc.cli import _bench_ranges, _bench_wait_mode
from rmc.device import Device
from rmc.errors import EpError
from rmc.realtime import CyberBeastMaster, ServoLoop, open_bus
from rmc.transport.can import CanLink, guess_can_channel


def bench(*, node_id=1, interface="studio", channel=None, bitrate=1000000, fd=False,
          data_bitrate=5000000, master_id=254, timeout=1.0, tty_baudrate=115200,
          enable=False, profile="hold", amplitude=.1, period=2., duration=5., rate=100.,
          mode="csp", kp=20., kd=1., input_mode=None, can_timeout=None, save=False,
          position_range=None):
    """Angles in output radians, durations in seconds. Motion requires enable=True."""
    if (type(enable) is not bool or type(save) is not bool or type(node_id) is not int or not 1 <= node_id <= 127
            or profile not in ("hold", "step", "sine")
            or mode not in ("csp", "mit") or not 0 < rate <= 500 or period <= 0 or duration <= 0
            or not all(math.isfinite(v) for v in (rate, period, duration, amplitude, kp, kd))
            or min(amplitude, kp, kd) < 0 or (position_range is not None and position_range not in (1., 12.5))):
        raise ValueError("Invalid bench node, profile, mode, timing, gains, amplitude or position range")
    channel = channel or ("0" if interface == "studio" else guess_can_channel(interface))
    with ExitStack() as stack:
        bus = open_bus(interface, channel, bitrate, fd, data_bitrate, tty_baudrate)
        stack.callback(bus.close)
        master = stack.enter_context(CyberBeastMaster(bus, master_id=master_id))
        link = CanLink(interface=interface, channel=channel, bitrate=bitrate, fd=fd, data_bitrate=data_bitrate,
                       node_id=node_id, master_id=master_id, timeout=timeout, bus=master.view_for(node_id))
        dev = Device(link=link)
        dev.fetch_descriptor()
        limits = _bench_ranges(dev)
        info = dev.info()
        initial = float(dev.read("telemetry.position"))
        report = dict(node=node_id, device=info, initial_position_rad=initial, initial_mode=dev.read("telemetry.mode"),
                      enabled=enable, profile=profile, control_mode=mode, requested_rate_hz=rate,
                      limits={name: limits[name] for name in ("p_max", "v_max", "i_max", "gr")})
        for name, value in (("config.input_mode", input_mode), ("config.can_timeout", can_timeout)):
            if value is not None:
                if dev.write(name, value, verify=True) != value:
                    raise EpError("Configuration readback mismatch: " + name)
        if save:
            dev.call("action.save")
            if "system.save_status" in dev.by_name:
                time.sleep(.15)
                if dev.read("system.save_status") != 1:
                    raise EpError("Device did not confirm saving the configuration")
        if not enable:
            return report
        # Both the MIT command and the 8-byte control feedback use the firmware's position scale.
        if limits["p_max"] <= 0:
            if position_range is None:
                raise ValueError("config.p_max has no explicit scale; specify --position-range 1 or 12.5")
            limits["ranges"].pos_max = position_range
        # RMC substitutes nominal limits for missing endpoints when inspecting older firmware.
        # Before motion require the measured current, velocity and gear settings.
        measured = [float(dev.read("config." + key)) for key in ("i_max", "v_max", "gr")]
        if not math.isfinite(initial) or not all(math.isfinite(v) and v > 0 for v in measured):
            raise ValueError("Invalid measured position or drive limits")
        if measured != [limits[k] for k in ("i_max", "v_max", "gr")]:
            raise ValueError("Drive limits changed during bench setup")
        excursion = 0 if profile == "hold" else amplitude
        if mode == "mit" and (abs(initial) + excursion > limits["ranges"].pos_max
                               or kp > limits["ranges"].kp_max or kd > limits["ranges"].kd_max):
            raise ValueError("Requested target or gains exceed the MIT encoding range")
        master.set_ranges(limits["ranges"])
        master.gear_ratio = limits["gr"]
        dev.call("action.clear_fault")
        if not _bench_wait_mode(dev, 0):
            raise EpError("Motor did not return to idle")

        def idle():
            dev.call("action.idle_mode")
            if not _bench_wait_mode(dev, 0):
                raise EpError("Unable to confirm return to idle")

        stack.callback(idle)  # Also covers a lost acknowledgement during the enable request.
        dev.call("action.motor_mode")
        if not _bench_wait_mode(dev, 2):
            raise EpError("Motor did not enter control mode")
        initial = float(dev.read("telemetry.position"))
        if not math.isfinite(initial):
            raise EpError("Invalid position feedback")
        loop = ServoLoop(master, {"joint": node_id}, rate=rate, mode=mode, gear_ratio=limits["gr"],
                         i_max=limits["i_max"], ranges=limits["ranges"], vel_limit=limits["v_max"], fd=fd)
        loop.seed("joint", initial)
        loop.set_gains(kp=kp, kd=kd)
        loop.set_target("joint", initial)
        stack.callback(loop.stop)
        loop.start()
        start = time.monotonic()
        last_feedback = start
        stamp = None
        count = 0
        total = squared = peak = 0.
        target = initial
        while True:
            elapsed = time.monotonic() - start
            state = master.state(node_id) or {}
            feedback = state.get("rsp", {})
            if feedback.get("err") or state.get("fault_alert") or loop.stats()["errors"]:
                raise EpError("Drive fault or control transmission failed")
            current_stamp = state.get("last_control_ts")
            if current_stamp is not None and current_stamp != stamp:
                stamp = current_stamp
                last_feedback = time.monotonic()
                error = abs(float(feedback["pos"]) - target)
                if not math.isfinite(error):
                    raise EpError("Invalid tracking feedback")
                count += 1
                total += error
                squared += error * error
                peak = max(peak, error)
            if time.monotonic() - last_feedback > .5:
                raise EpError("No fresh control feedback for 500 ms")
            if elapsed >= duration:
                break
            offset = 0.
            if profile == "sine":
                offset = amplitude * math.sin(2 * math.pi * elapsed / period)
            elif profile == "step":
                offset = amplitude if elapsed % period < period / 2 else -amplitude
            target = initial + offset
            loop.set_target("joint", target)
            time.sleep(min(.02, duration - elapsed))
        loop.stop()
        if not count:
            raise EpError("No tracking samples received")
        report.update(initial_position_rad=initial, samples=count, mean_abs_error_rad=total/count,
                      rms_error_rad=math.sqrt(squared/count), max_abs_error_rad=peak,
                      servo=loop.stats(), received=master.frames_rx, dropped=master.frames_dropped)
        return report
