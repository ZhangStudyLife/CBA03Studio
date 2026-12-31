"""Version 1 newline-delimited JSON requests and responses."""
import json
import math

from . import Network

METHODS = {
    "info": {}, "tree": {}, "get": {"name": "string"},
    "set": {"name": "string", "value": "endpoint value"},
    "call": {"name": "string"}, "backup": {},
    "restore": {"values": "object", "apply?": "boolean (default false)"},
}

MAX_REQUEST_CHARS = 256 * 1024


def _number(text):
    value = float(text)
    if not math.isfinite(value):
        raise ValueError("Expected a finite JSON number")
    return value


def request(network, message, default_node=1):
    if not isinstance(message, dict):
        raise ValueError("Expected a JSON object")
    method = message.get("method")
    if not isinstance(method, str) or method not in METHODS:
        raise ValueError("Unknown method: " + str(method))
    params = message.get("params", {})
    spec = METHODS[method]
    if not isinstance(params, dict) or not all(k in params for k in spec if not k.endswith("?")) or (
            params.keys() - {k.rstrip("?") for k in spec}):
        raise ValueError("Invalid parameters for " + method)
    if "name" in params and not isinstance(params["name"], str):
        raise ValueError("name must be a string")
    if method == "restore" and (not isinstance(params["values"], dict) or type(params.get("apply", False)) is not bool):
        raise ValueError("restore needs an object and an optional boolean apply")
    dev = network.node(message.get("node", default_node))
    if method == "info":
        return dev.info()
    if method == "tree":
        return dev.endpoints
    if method == "get":
        return dev.read(params["name"])
    if method == "set":
        return dev.write(params["name"], params["value"])
    if method == "call":
        return dev.call(params["name"])
    if method == "backup":
        return dev.backup()
    return dev.restore(params["values"], dry_run=not params.get("apply", False))


def serve(source, sink, *, node_id=1, **connection):
    with Network(**connection) as network:
        while line := source.readline(MAX_REQUEST_CHARS + 1):
            response = {"id": None}
            try:
                if len(line) > MAX_REQUEST_CHARS and not line.endswith("\n"):
                    while line and not line.endswith("\n"):
                        line = source.readline(MAX_REQUEST_CHARS)
                    raise ValueError("JSON request exceeds 256 Ki characters")
                msg = json.loads(line, parse_float=_number, parse_constant=_number)
                if isinstance(msg, dict):
                    response["id"] = msg.get("id")
                response["result"] = request(network, msg, node_id)
                encoded = json.dumps(response, ensure_ascii=False, allow_nan=False)
            except Exception as exc:
                encoded = json.dumps({"id": response["id"], "error": str(exc)}, ensure_ascii=False)
            print(encoded, file=sink, flush=True)
