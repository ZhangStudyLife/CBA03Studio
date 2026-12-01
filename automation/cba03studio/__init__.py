"""Public Studio SDK. Device objects expose the manufacturer's typed endpoint tree."""
from contextlib import AbstractContextManager

import rmc
from rmc.device import Device
from rmc.transport.can import CanBusManager
from .bench import bench

API_VERSION = 1


def connect(node_id=1, interface="studio", channel=None, **options):
    """Open a single motor. For several CAN nodes use Network to share one adapter."""
    if type(node_id) is not int or not 1 <= node_id <= 127:
        raise ValueError("node must be an integer from 1 to 127")
    if interface == "studio" and channel is None:
        channel = "0"
    return rmc.connect(node_id=node_id, interface=interface, channel=channel, **options)


class Network(AbstractContextManager):
    def __init__(self, interface="studio", channel=None, **options):
        self.options = dict(options, interface=interface, channel="0" if channel is None and interface == "studio" else channel)
        self.manager = CanBusManager()
        self.devices = {}

    def node(self, node_id):
        if type(node_id) is not int or not 1 <= node_id <= 127:
            raise ValueError("node must be an integer from 1 to 127")
        if node_id not in self.devices:
            device = Device(link=self.manager.link(node_id=node_id, **self.options))
            device.fetch_descriptor()
            self.devices[node_id] = device
        return self.devices[node_id]

    def __exit__(self, *exc):
        self.devices.clear()
        self.manager.close()
