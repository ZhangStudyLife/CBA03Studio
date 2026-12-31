"""Run the RMC single-joint tracking bench and return machine-readable measurements."""
from contextlib import ExitStack
import math
import time

from rmc.cli import _bench_wait_mode
from rmc.device import Device
from rmc.errors import EpError
from rmc.realtime import CyberBeastMaster, MitRanges, ServoLoop, open_bus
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
        # The upstream diagnostic helper substitutes nominal ranges on read failures.
        # These values drive the actual command encoder, so read them directly.
        limits = {name: float(dev.read("config." + name)) for name in ("p_max", "v_max", "i_max", "gr")}
        info = dev.info()
        initial = float(dev.read("telemetry.position"))
        report = dict(node=node_id, device=info, initial_position_rad=initial, initial_mode=dev.read("telemetry.mode"),
                      enabled=enable, profile=profile, control_mode=mode, requested_rate_hz=rate,
                      limits=limits)
        if enable:
            if (not math.isfinite(initial) or not all(math.isfinite(v) for v in limits.values())
                    or min(limits["v_max"], limits["i_max"], limits["gr"]) <= 0 or limits["p_max"] < 0):
                raise ValueError("Invalid measured position or drive limits")
            if not dev.read("config.pre_calibrated"):
                raise EpError("Motor is not calibrated")
            if report["initial_mode"] != 0 or dev.read("telemetry.fault") != 0:
                raise EpError("Stop the motor and resolve faults before running bench")
            watchdog = float(dev.read("config.can_timeout") if can_timeout is None else can_timeout)
            if not math.isfinite(watchdog) or watchdog < 30 or 1000 / rate >= min(watchdog, 500):
                raise ValueError("Bench requires an active CAN watchdog and a shorter command interval")
            # The MIT frame and the 8-byte control response both use the position scale.
            scale = limits["p_max"] or position_range
            if not scale:
                raise ValueError("config.p_max has no explicit scale; specify --position-range 1 or 12.5")
            ranges = MitRanges(pos_max=scale, vel_max=limits["v_max"], cur_max=limits["i_max"] * limits["gr"])
            if mode == "mit":
                kp_max = float(dev.read("config.kp_max"))
                kd_max = float(dev.read("config.kd_max"))
                tau = float(dev.read("config.mit_tau_max")) if "config.mit_tau_max" in dev.by_name else 0
                if not tau:
                    tau = limits["i_max"] * float(dev.read("config.kt")) * limits["gr"]
                if (not all(math.isfinite(v) and v >= 0 for v in (kp_max, kd_max, tau))
                        or tau <= 0 or kp > kp_max or kd > kd_max):
                    raise ValueError("Invalid MIT torque or gain limits")
                ranges.kp_max, ranges.kd_max, ranges.tau_max = kp_max or 1., kd_max or 1., tau
            excursion = 0 if profile == "hold" else amplitude

            def check_position(position):
                if not math.isfinite(position) or abs(position) + excursion > scale:
                    raise ValueError("Requested target or feedback exceeds position range")

            check_position(initial)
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
        if any(float(dev.read("config." + key)) != value for key, value in limits.items()):
            raise ValueError("Drive limits changed during bench setup")
        if (dev.read("telemetry.mode") != 0 or dev.read("telemetry.fault") != 0
                or float(dev.read("config.can_timeout")) != watchdog):
            raise EpError("Motor state or watchdog changed during bench setup")
        master.set_ranges(ranges)
        master.gear_ratio = limits["gr"]

        def idle():
            dev.call("action.idle_mode")
            if not _bench_wait_mode(dev, 0):
                raise EpError("Unable to confirm return to idle")

        stack.callback(idle)  # Also covers a lost acknowledgement during the enable request.
        dev.call("action.motor_mode")
        if not _bench_wait_mode(dev, 2):
            raise EpError("Motor did not enter control mode")
        initial = float(dev.read("telemetry.position"))
        check_position(initial)
        loop = ServoLoop(master, {"joint": node_id}, rate=rate, mode=mode, gear_ratio=limits["gr"],
                         i_max=limits["i_max"], ranges=ranges, vel_limit=limits["v_max"], fd=fd)
        loop.seed("joint", initial)
        loop.set_gains(kp=kp, kd=kd)
        loop.set_target("joint", initial)
        stack.callback(loop.stop)
        stamp = (master.state(node_id) or {}).get("last_control_ts")
        loop.start()
        start = time.monotonic()
        last_feedback = start
        count = 0
        total = squared = peak = 0.
        target = initial
        while True:
            elapsed = time.monotonic() - start
            state = master.state(node_id) or {}
            feedback = state.get("rsp", {})
            if (feedback.get("err") or state.get("fault_alert") or state.get("hb", {}).get("err_flags")
                    or loop.stats()["errors"]):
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
            time.sleep(min(.02, 1 / rate, duration - elapsed))
        loop.stop()
        if not count:
            raise EpError("No tracking samples received")
        report.update(initial_position_rad=initial, samples=count, mean_abs_error_rad=total/count,
                      rms_error_rad=math.sqrt(squared/count), max_abs_error_rad=peak,
                      servo=loop.stats(), received=master.frames_rx, dropped=master.frames_dropped)
        return report
